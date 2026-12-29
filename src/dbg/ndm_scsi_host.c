/**************************************************************************
** ONE SCSI COMMAND THROUGH ND'S SCSI CONTROLLER - see ndm_scsi_host.h   **
**                                                                       **
** The order of the register writes follows SINTRAN's own driver          **
** (IP-P2-SCSI-DRIV.NPL: SELEC, NEWPH).                                   **
**                                                                       **
** Ronny Hansen                                                          **
***************************************************************************/
#include "ndm_scsi_host.h"

/* Offsets of the card's registers; an odd one is written. */
#define WLMAR   001u
#define RSTAU   004u
#define WCONT   005u
#define WHMAR   007u
/* The NCR 5386's registers: 040 + 2 * number, plus 1 to write. */
#define NCR_DATA      040u
#define NCR_COMMAND   043u
#define NCR_DEST_ID   047u
#define NCR_AUX       050u
#define NCR_INTERRUPT 054u
#define NCR_COUNT     071u  /* high; 073 middle, 075 low */

#define ST_READY      (1u << 3)
#define ST_ERROR      (1u << 4)
#define GO            (1u << 2)
#define CLEAR_CARD    (1u << 4)
#define BUS_RESET     (1u << 10)
#define GO_DMA        (1u << 5)
#define GO_TO_MEMORY  (1u << 6)

#define INT_COMPLETE     0x01u
#define INT_BUS_SERVICE  0x02u
#define INT_DISCONNECTED 0x04u

#define CMD_MESSAGE_ACCEPTED 004u
#define CMD_SELECT_ATN       010u
#define CMD_TRANSFER_BYTE    0124u
#define CMD_TRANSFER_DMA     0224u

/* Select waits 200 x 1024 clocks of 10 MHz, 20.48 ms, as SINTRAN has it. */
#define SELECT_COUNT 0310u

/* MSG, C/D and I/O in bits 5, 4, 3 of the auxiliary status. */
enum
{
    PHASE_DATA_OUT = 0, PHASE_DATA_IN = 1, PHASE_COMMAND = 2, PHASE_STATUS = 3,
    PHASE_MESSAGE_OUT = 6, PHASE_MESSAGE_IN = 7
};

static void set_count(const ndm_scsi_host *h, uint32_t n)
{
    h->write(h->base + NCR_COUNT, (uint16_t)((n >> 16) & 0xFFu));
    h->write(h->base + NCR_COUNT + 2u, (uint16_t)((n >> 8) & 0xFFu));
    h->write(h->base + NCR_COUNT + 4u, (uint16_t)(n & 0xFFu));
}

/* The last answer of the chip, for ndm_scsi_command_steps(). */
static unsigned g_steps, g_last_phase, g_last_interrupt;
static uint16_t g_last_status;

/* The chip's command is written: start the card and wait for its answer.
 * @return the chip's interrupt bits, 0 when it went wrong */
static unsigned go(const ndm_scsi_host *h, unsigned control, unsigned *phase)
{
    uint16_t status;

    g_steps++;
    g_last_interrupt = 0u;
    h->write(h->base + WCONT, (uint16_t)(control | GO));
    while (((status = h->read(h->base + RSTAU)) & ST_READY) == 0u)
        if (!h->wait())
        {
            g_last_status = status;
            return 0u;
        }
    g_last_status = status;
    if ((status & ST_ERROR) != 0u)
        return 0u;
    /* The phase first: reading the interrupt lets the chip follow the bus again. */
    *phase = (h->read(h->base + NCR_AUX) >> 3) & 7u;
    g_last_phase     = *phase;
    g_last_interrupt = h->read(h->base + NCR_INTERRUPT) & 0xFFu;
    return g_last_interrupt;
}

void ndm_scsi_command_steps(unsigned *steps, unsigned *phase, unsigned *interrupt, uint16_t *card)
{
    *steps     = g_steps;
    *phase     = g_last_phase;
    *interrupt = g_last_interrupt;
    *card      = g_last_status;
}

static int command(const ndm_scsi_host *h, unsigned id, const uint8_t *cdb, unsigned cdb_bytes,
                   uint32_t at, uint32_t bytes, uint32_t *left)
{
    unsigned phase = 0u, got, turn, i;
    int      status = -1;

    *left = bytes;
    for (i = 0u; i < cdb_bytes; i += 2u)
        h->store(h->cdb_at + i / 2u, (uint16_t)((cdb[i] << 8) | cdb[i + 1u]));

    h->write(h->base + WCONT, 0u);
    h->write(h->base + NCR_DEST_ID, (uint16_t)id);
    set_count(h, SELECT_COUNT);
    h->write(h->base + NCR_COMMAND, CMD_SELECT_ATN);
    if (go(h, 0u, &phase) != INT_COMPLETE)
        return -1;
    got = go(h, 0u, &phase);

    for (turn = 0u; turn < 10u && got == INT_BUS_SERVICE; turn++)
    {
        const unsigned now = phase;

        switch (now)
        {
        case PHASE_MESSAGE_OUT:                     /* IDENTIFY, unit 0 */
            h->write(h->base + NCR_COMMAND, CMD_TRANSFER_BYTE);
            h->write(h->base + NCR_DATA + 1u, 0200u);
            got = go(h, 0u, &phase);
            break;
        case PHASE_COMMAND:
        case PHASE_DATA_IN:
        case PHASE_DATA_OUT:
        {
            const uint32_t from = (now == PHASE_COMMAND) ? h->cdb_at : at;
            const unsigned way  = GO_DMA | ((now == PHASE_DATA_IN) ? GO_TO_MEMORY : 0u);

            /* The direction first: from the chip's command on the words may move. */
            h->write(h->base + WCONT, (uint16_t)way);
            h->write(h->base + WHMAR, (uint16_t)(from >> 16));
            h->write(h->base + WLMAR, (uint16_t)from);
            set_count(h, (now == PHASE_COMMAND) ? cdb_bytes : bytes);
            h->write(h->base + NCR_COMMAND, CMD_TRANSFER_DMA);
            got = go(h, way, &phase);
            if (now != PHASE_COMMAND)
                *left = ((uint32_t)(h->read(h->base + NCR_COUNT - 1u) & 0xFFu) << 16) |
                        ((uint32_t)(h->read(h->base + NCR_COUNT + 1u) & 0xFFu) << 8) |
                        (h->read(h->base + NCR_COUNT + 3u) & 0xFFu);
            break;
        }
        case PHASE_STATUS:
            h->write(h->base + NCR_COMMAND, CMD_TRANSFER_BYTE);
            got    = go(h, 0u, &phase);
            status = h->read(h->base + NCR_DATA) & 0xFF;
            break;
        case PHASE_MESSAGE_IN:                      /* COMMAND COMPLETE; the bus is free then */
            h->write(h->base + NCR_COMMAND, CMD_TRANSFER_BYTE);
            if (go(h, 0u, &phase) != INT_COMPLETE)
                return -1;
            (void)h->read(h->base + NCR_DATA);
            h->write(h->base + NCR_COMMAND, CMD_MESSAGE_ACCEPTED);
            return (go(h, 0u, &phase) == INT_DISCONNECTED) ? status : -1;
        default:
            return -1;
        }
    }
    return -1;
}

int ndm_scsi_command(const ndm_scsi_host *h, unsigned id, const uint8_t *cdb, unsigned cdb_bytes,
                     uint32_t at, uint32_t bytes, uint32_t *left)
{
    int status;

    g_steps = 0u;
    status  = command(h, id, cdb, cdb_bytes, at, bytes, left);

    if (status < 0)
    {
        /* As SINTRAN's SCRST: clear the card, and a pulse on the SCSI bus's reset
         * line, or a drive that still has the bus would keep it. */
        h->write(h->base + WCONT, CLEAR_CARD);
        h->write(h->base + WCONT, BUS_RESET);
        h->write(h->base + WCONT, 0u);
    }
    return status;
}
