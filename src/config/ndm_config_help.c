/**************************************************************************
** LOKI CONFIGURATION - `config help`: what to type for what you want     **
**                                                                        **
** Short pages, one per subject, each a job somebody has to do (add a     **
** controller, change a disc, ...) with the commands in the order they    **
** are typed. The table of devices is made from the same numbers the      **
** commands are checked against, so it cannot be out of date.             **
**                                                                        **
** A line that starts with four spaces and "config " is a command that    **
** works as it stands on a factory-set LOKI, in the order of the page;    **
** what follows " #" explains it. test/host/test_config_cmd.c types every **
** one of them. A line with <...> shows the form only.                    **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#include <stdio.h>      /* snprintf only - text goes out through the port */
#include <string.h>
#include <strings.h>

#include "ndm_config.h"
#include "ndm_config_fw.h"
#include "ndm_config_port.h"
#if NDM_ENABLE_BUSSIM
#include "nd_devices.h"
#endif

typedef struct
{
    const char *name;       /* what is typed after `config help` */
    const char *also;       /* other words for it, each between spaces */
    const char *what;       /* its line on the first page */
    const char *text;       /* NULL = made by show_devices() */
} help_page;

#define NL "\r\n"

static const char HELP_SCSI[] =
    "SCSI: discs and a tape on one controller" NL
    NL
    "There is room for one controller with 4 discs and 1 tape. The file name" NL
    "decides what drive the ID gets: a name ending in .tap is a tape drive" NL
    "(Tandberg TDC 3600), any other name is a disc." NL
    NL
    "Make an empty tape first, here one of 60 MB:" NL
    "    dos" NL
    "    mktape /scsi/BACKUP.TAP 60" NL
    "    exit" NL
    NL
    "Then the controller and its drives:" NL
    "    config device add scsi 0" NL
    "    config image scsi 0 0 DISC.IMG       # controller 0, ID 0: a disc" NL
    "    config image scsi 0 4 BACKUP.TAP     # controller 0, ID 4: a tape" NL
    "    config save" NL
    "    config restart" NL
    NL
    "The first number is the controller, the one from `device add scsi 0`. The" NL
    "second is the SCSI ID, 0 to 6, the address on the SCSI cable; 7 is the" NL
    "controller itself. Any ID does, if SINTRAN is set up for the same one." NL
    "The files are in /scsi." NL
    NL
    "Another cartridge or disc of the same sort goes in at once, with no restart:" NL
    "    config image scsi 0 4 TAPE2.TAP" NL
    "A drive at an ID that had none, or a disc where the tape was, needs save and" NL
    "restart." NL
    NL
    "To start the ND-100 from the disc, type 21560& at its # prompt, or set the" NL
    "load switch of an ND-110 or ND-120 to 9. The disc must have ID 0, and" NL
    "floppy controller 0 must be there (`config device add floppy 0`): ND starts" NL
    "SCSI through it. No diskette is needed." NL;

static const char HELP_DISCS[] =
    "DISCS AND DISKETTES: put an image file in a drive" NL
    NL
    "    config image smd  0 2 PACK3.IMG" NL
    "                 |    | | |" NL
    "                 |    | | the file on the SD card" NL
    "                 |    | which drive on it, from 0 (SCSI: the SCSI ID)" NL
    "                 |    which controller: 0 as in `config device add smd 0`" NL
    "                 what kind of controller" NL
    NL
    "It works at once, SINTRAN sees another disc in the drive. `config save` keeps" NL
    "it over a power cut." NL
    NL
    "    config image floppy 0 0 SINTRAN.IMG  # floppy controller 0, drive 0" NL
    "    config image smd 0 1 WORK.IMG        # SMD controller 0, drive 1" NL
    "    config image smd 0 1 -               # take it out again" NL
    "    config save" NL
    NL
    "One file can be in one drive only: two would write over each other. To move it," NL
    "take it out of the first drive, then put it in the other." NL
    NL
    "Files are on the SD card, in the folder of their kind: /floppy /smd /wd /scsi." NL
    "Anywhere else, give the whole path: /old/PACK1.IMG. No spaces in the name." NL
    "`dos`, then `dir /smd`, shows what is there." NL
    NL
    "Diskettes have a shorter way: `floppy 0 GAMES.IMG` changes the one in drive 0," NL
    "`floppy` alone gives a list to pick from." NL
    NL
    "Let SINTRAN release the directory before you change a disc it is using." NL;

static const char HELP_WINCHESTER[] =
    "WINCHESTER: the older ND hard disc controller (3041), two drives" NL
    NL
    "In place of the SMD controller:" NL
    "    config device remove smd 0           # its images are forgotten too" NL
    "    config device add winchester 0" NL
    "    config image winchester 0 0 WD0.IMG  # controller 0, drive 0; file in /wd" NL
    "    config save" NL
    "    config restart" NL
    NL
    "Leave out the first line to have both." NL
    NL
    "The size of the file says which drive it is:" NL
    "    14155776  14 MB      22302720  21 MB      22947840  23 MB" NL
    "    28256256  28 MB      45895680  45 MB      75350016  74 MB" NL;

static const char HELP_TERMINALS[] =
    "TERMINALS: up to 8 lines" NL
    NL
    "The factory setting has four, thumbwheels 1 to 4. Four more:" NL
    "    config device add terminal 5" NL
    "    config device add terminal 6" NL
    "    config device add terminal 7" NL
    "    config device add terminal 8" NL
    "    config save" NL
    "    config restart" NL
    NL
    "Line 1 is the first terminal in the list `config` shows, line 2 the second, and" NL
    "so on. Terminal 1 (IOX 0300) is the ND-100's console: take it out if the ND-100" NL
    "has its own:" NL
    "    config device remove terminal 1" NL
    NL
    "Use a line: telnet to LOKI over the Wi-Fi and pick it from the menu, or type" NL
    "`advanced on` and `connect 2` here (Ctrl-\\ comes back)." NL;

static const char HELP_HDLC[] =
    "HDLC: a link to another ND machine, over the Wi-Fi" NL
    NL
    "    config device add hdlc 1             # thumbwheels are 1 to 5 here, not 0" NL
    "    config save" NL
    "    config restart" NL
    NL
    "There is room for two. The first in the list is channel 0, the second 1." NL
    NL
    "Then say where the link goes:" NL
    "    network hdlc 0 listen 5001              wait for the other end to call" NL
    "    network hdlc 0 dial 192.168.1.50 5001   or call the other end" NL
    "    network hdlc 0 off" NL
    "    network restart                         and use it" NL
    "One end listens, the other dials. `network` shows the state of each line," NL
    "`network help hdlc` explains more." NL;

static const char HELP_MEMORY[] =
    "MEMORY: LOKI as a memory card for the ND-100" NL
    NL
    "    config memory <start> <size>" NL
    NL
    "Both in words, in steps of 16K words. A number that starts with 0 is octal, as" NL
    "ND writes them, any other is decimal." NL
    NL
    "    0040000   16K words  32 KB        01000000  256K words  512 KB" NL
    "    0200000   64K words 128 KB        02000000  512K words    1 MB" NL
    "    0400000  128K words 256 KB        04000000    1M words    2 MB  (the most)" NL
    NL
    "The machine has 1M words of its own, LOKI gives it 512K words more after them:" NL
    "    config memory 04000000 02000000" NL
    "    config save" NL
    "    config restart" NL
    NL
    "Take it away again:" NL
    "    config memory off" NL
    NL
    "It must NOT cover an address where another memory card answers. Restart LOKI" NL
    "only while the ND-100 is stopped: what is in the memory is lost." NL;

static const char HELP_SAVE[] =
    "SAVE, BACK UP, UNDO" NL
    NL
    "There are two configurations: the SAVED one, which the commands here change," NL
    "and the RUNNING one, what LOKI was started with." NL
    "    config                               # show the saved one" NL
    "    config running                       # show the running one" NL
    NL
    "Keep the changes, and start with them:" NL
    "    config save" NL
    "    config restart" NL
    "While it saves (about 0.1 s) and restarts, LOKI does not answer the ND-100:" NL
    "stop SINTRAN first. If the ND-100 is using LOKI's memory the save is refused;" NL
    "`config save force` does it all the same." NL
    NL
    "Undo changes that are not saved: `config restart` alone." NL
    NL
    "Back up to /loki.cfg on the SD card, a text file you can also edit on a PC:" NL
    "    config sd-save" NL
    "Get it back, or set up another LOKI the same way:" NL
    "    config sd-load                       # then look at it with `config`" NL
    "    config save" NL
    "    config restart" NL
    NL
    "Start again from the factory setting. This also takes all images out:" NL
    "    config defaults" NL;

static const char HELP_EXAMPLES[] =
    "WHOLE MACHINES: type the lines, then `config save` and `config restart`" NL
    NL
    "1. Diskettes and one SMD disc. The factory setting has the controllers:" NL
    "    config defaults" NL
    "    config image smd 0 0 SMD0.IMG" NL
    "    config image floppy 0 0 TPE.IMG" NL
    NL
    "2. The same, and a second floppy controller, SCSI disc and tape, two HDLC:" NL
    "    config device add floppy 1" NL
    "    config device add scsi 0" NL
    "    config image scsi 0 0 DISC.IMG" NL
    "    config image scsi 0 4 BACKUP.TAP" NL
    "    config device add hdlc 1" NL
    "    config device add hdlc 2" NL
    NL
    "3. A machine with its own disc and console: only a floppy and terminals:" NL
    "    config defaults" NL
    "    config device remove smd 0" NL
    "    config device remove lineprinter 0" NL
    "    config device remove terminal 1" NL
    "    config device add terminal 5" NL;

static const char HELP_TROUBLE[] =
    "WHEN IT DOES NOT WORK" NL
    NL
    "\"refused: no such controller (add the device first)\"" NL
    "  An image needs its controller: `config device add ...` first. `config` shows" NL
    "  which there are." NL
    "\"refused: a device of this kind already uses that address\"" NL
    "  Take another thumbwheel. `config help devices` shows them all." NL
    "\"cannot open X.IMG\"" NL
    "  The file is not on the card, or not in the folder of its kind. The name stays" NL
    "  in the configuration. Look with `dos`, `dir /smd`." NL
    "\"room for ... (the rest are left out)\"" NL
    "  The configuration names more controllers than LOKI has room for. The first" NL
    "  ones in the list are built." NL
    "The ND-100 does not see the device" NL
    "  `config running` must show it: if only `config` does, save and restart. No" NL
    "  other card in the machine may have the same thumbwheel and address. SINTRAN" NL
    "  must know the device too: LOKI cannot tell it." NL
    "The ND-100 does not start from the SCSI disc with 21560&" NL
    "  It takes SCSI controller 0, floppy controller 0 and a disc at ID 0. See" NL
    "  `config help scsi`." NL
    "The disc is there, but \"not ready\"" NL
    "  No image in that drive: `config running` shows them at the end." NL;

static const help_page PAGES[] = {
    { "devices",    " device kinds kind thumbwheel lineprinter printer tape iox ", "what LOKI can be, thumbwheels and addresses", NULL },
    { "discs",      " disc disk disks image images floppy diskette smd ", "put an image in a drive, change a diskette", HELP_DISCS },
    { "scsi",       " streamer ",                    "SCSI discs and tape",                 HELP_SCSI },
    { "winchester", " wd ",                          "the older hard disc controller",      HELP_WINCHESTER },
    { "terminals",  " terminal console ",            "more terminals, how to reach them",   HELP_TERMINALS },
    { "hdlc",       " link xmsg cosmos ",            "a link to another ND machine",        HELP_HDLC },
    { "memory",     " ram ",                         "LOKI as a memory card",               HELP_MEMORY },
    { "save",       " restart sd-save sd-load defaults running backup undo ", "keep, back up, undo, start again", HELP_SAVE },
    { "examples",   " example ",                     "whole machines, ready to type",       HELP_EXAMPLES },
    { "trouble",    " errors error refused ",        "what the messages mean",              HELP_TROUBLE },
};

#define PAGE_COUNT (sizeof PAGES / sizeof PAGES[0])

static void out(const char *text)
{
    ndm_config_hw_port.out(text);
}

static void show_devices(void)
{
    static const char *const WHAT[NDM_KIND_COUNT] = {
        [NDM_KIND_TERMINAL]    = "terminal line",
        [NDM_KIND_LINEPRINTER] = "line printer",
        [NDM_KIND_TAPE400]     = "paper tape reader",
        [NDM_KIND_FLOPPY]      = "floppy controller",
        [NDM_KIND_SMD]         = "SMD disc controller",
        [NDM_KIND_WINCHESTER]  = "Winchester disc controller",
        [NDM_KIND_HDLC]        = "HDLC link",
        [NDM_KIND_SCSI]        = "SCSI controller",
    };
    char     line[120];
    unsigned k, tw;

    out("DEVICES: what LOKI can be" NL NL
        "    config device add <kind> <thumbwheel>" NL
        "    config device remove <kind> <thumbwheel>" NL NL
        "The thumbwheel is the number switch on ND's own card. It says which one of its" NL
        "kind the card is, and so which address (IOX) it answers on: the first floppy" NL
        "controller is 0, the second 1. Terminals and HDLC links count from 1." NL NL
        "  kind         thumbwheel  drives  IOX address, from the lowest thumbwheel" NL);
    for (k = 1u; k < NDM_KIND_COUNT; k++)
    {
        const ndm_kind kind = (ndm_kind)k;
        const unsigned lo = ndm_kind_min_tw(kind), hi = ndm_kind_max_tw(kind);
        char           range[8], units[4];
        int            n;

        snprintf(range, sizeof range, "%u-%u", lo, hi);
        snprintf(units, sizeof units, "%u", (unsigned)ndm_kind_units(kind));
        n = snprintf(line, sizeof line, "  %-12s %-11s %-7s", ndm_kind_name(kind), range,
                     (ndm_kind_units(kind) != 0u) ? units : "-");
        /* Terminals 0 and 1 are one address, and there are many: show the first. */
        for (tw = (kind == NDM_KIND_TERMINAL) ? 1u : lo; tw <= hi && n < 66 && ndm_kind_iox(kind, (uint8_t)tw) != 0u; tw++)
            n += snprintf(&line[n], sizeof line - (size_t)n, " %04o", (unsigned)ndm_kind_iox(kind, (uint8_t)tw));
        if (tw <= hi)
            n += snprintf(&line[n], sizeof line - (size_t)n, " ...");
        snprintf(&line[n], sizeof line - (size_t)n, NL);
        out(line);
    }
    out(NL "Drives are numbered from 0. All that together does not fit in LOKI. Room for:" NL "  ");
#if NDM_ENABLE_BUSSIM
    out(nd_devices_room());
#else
    out("nothing: this firmware has no devices");
#endif
    out(NL "A change that asks for more is noted at once: what is too much is left out." NL NL);
    for (k = 1u; k < NDM_KIND_COUNT; k++)
    {
        snprintf(line, sizeof line, "  %-12s %s" NL, ndm_kind_name((ndm_kind)k), WHAT[k]);
        out(line);
    }
    out(NL "A second floppy controller:" NL
        "    config device add floppy 1" NL
        "    config image floppy 1 0 TOOLS.IMG    # controller 1, drive 0" NL
        "    config save" NL
        "    config restart" NL NL
        "A device that is taken out takes its images out of the configuration with it." NL
        "The files stay on the card." NL);
}

static void show_first_page(void)
{
    char     line[96];
    unsigned i;

    out("config: which ND devices LOKI is, and which image is in which drive" NL NL
        "Look:     config                        the saved configuration" NL
        "          config running                what LOKI was started with" NL
        "Devices:  config device add <kind> <thumbwheel>" NL
        "          config device remove <kind> <thumbwheel>" NL
        "Images:   config image <kind> <controller> <drive> <file>     - takes it out" NL
        "          for example  config image scsi 0 4 BACKUP.TAP  is SCSI controller 0," NL
        "          the drive with SCSI ID 4. Controllers and drives count from 0." NL
        "Memory:   config memory <start> <size>  or  config memory off" NL
        "Keep:     config save                   then  config restart" NL
        "Card:     config sd-save                back up to " NDM_CONFIG_SD_PATH "; config sd-load gets it" NL
        "Again:    config defaults               the factory setting" NL NL
        "An image changes at once. Devices and memory change when LOKI restarts:" NL
        "change, `config save`, `config restart`, then restart SINTRAN." NL NL
        "More, with the commands to type:  config help <word>" NL);
    for (i = 0u; i < PAGE_COUNT; i++)
    {
        snprintf(line, sizeof line, "  %-11s %s" NL, PAGES[i].name, PAGES[i].what);
        out(line);
    }
}

const char *ndm_config_help_page(unsigned i)
{
    return (i < PAGE_COUNT) ? PAGES[i].name : NULL;
}

void ndm_config_help(const char *word)
{
    unsigned i;

    if (word == NULL || *word == '\0')
    {
        show_first_page();
        return;
    }
    for (i = 0u; i < PAGE_COUNT; i++)
    {
        const size_t n = strlen(word);
        const char  *p;
        bool         hit = strcasecmp(word, PAGES[i].name) == 0;

        for (p = PAGES[i].also; !hit && *p != '\0'; p++)
            hit = *p == ' ' && strncasecmp(p + 1, word, n) == 0 && p[1u + n] == ' ';
        if (hit)
        {
            if (PAGES[i].text != NULL)
                out(PAGES[i].text);
            else
                show_devices();
            return;
        }
    }
    out("No help on that word." NL NL);
    show_first_page();
}
