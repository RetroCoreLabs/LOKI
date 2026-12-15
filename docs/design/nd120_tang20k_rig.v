// ============================================================================
// nd120_tang20k_rig.v  -  Tang Nano 20K TOP for the ND-120 bus BRING-UP RIG
//
// SKELETON (UNVALIDATED, NOT COMPILED HERE). Port list matches
// docs/design/nd120_tang20k_rig.cst one-for-one so the physical dupont wiring,
// the .cst pin lock, and this RTL are one source of truth. See the rig-wiring
// diagram and docs/TANG-RIG.md (was TANG-LATCH-EMULATION.md).
//
// What this module IS: the FPGA-side twin of the card's latch glue. The Olimex
// Pico runs the REAL `card` firmware (nd_bus_gpio.c) and drives the SAME pins it
// would on the PCB; here the 74LVC574 input/output latches + the 74LVT245 are
// MODELLED in fabric, and the emulated ND-120 bus/CPU (from the nd-120 repo)
// sits behind them. Nothing on the Pico side is stubbed.
//
// What this module is NOT (yet): the ND-120 CPU core is NOT instantiated here.
// That RTL lives in the nd-120 repo and is owned by a separate effort; wiring
// this rig top to it is the DEFERRED Tier-1/Tier-2 step. Until then the emulated
// bus is a placeholder (see the TODO(cpu) markers) so the latch behaviour can be
// brought up against nd_bus_gpio.c on its own.
//
// Direction is from the FPGA's point of view (opposite the Pico firmware names):
//   i_*  = Pico drives  -> FPGA input     o_*  = Tang drives -> Pico samples (FPGA output)
//   io_* = shared 8-bit latched data bus (INOUT / tri-state)
//
// POLARITY ON THE WIRES (2026-12-02).
// The wires carry what the Pico's PINS carry on the card, not the ND bus level.
// On the card there is one inverter between the bus and each control pin
// (src/hal/rp2350-card/nd_bus_pins.h, "POLARITY AT THE GPIO PINS"):
//   o_*  (the eleven sniffs, BERROR among them): the card has a 74LVC14A
//        INVERTER in front of the pin. The firmware reads 1 = line ASSERTED,
//        0 = released. This top therefore drives  o_x = ~(bus line x), and on
//        an idle bus ALL ELEVEN WIRES ARE 0. The "/" in a port comment names
//        the bus line; it does not mean the wire is active low.
//   i_*_out (BAPR, BDRY, BINPUT, BDAP, BREQ): NOT inverted. Wire 0 = the Pico
//        asserts the line, 1 = released. Join them to the wired-AND bus as they are.
//   i_oe_in0..2, i_bd_oe_bus: 0 = enabled, idle 1.   i_le_out0..2: RISING edge
//        loads, idle 0.   i_le_int: RISING edge loads, idle 1 - the Pico pulses
//        it LOW and the edge that ends the pulse loads (since 2026-12-15).
//   io_dbus: the bus LEVEL of BD, not inverted (the firmware complements).
//   While the Pico is in reset its pins are NOT at these idle levels (pull-down
//   on, GPIO3 pulled up on the module): see TANG-RIG.md (was nd120_tang20k_rig-BUILD.md).
//
// Ronny Hansen
// ============================================================================
`default_nettype none

module nd120_tang20k_rig (
    // ---- clock / reset -----------------------------------------------------
    input  wire        clk,          // 27 MHz onboard oscillator  (ball 4)
    input  wire        rst_n,        // active-low reset, e.g. S1  (ball 88)

    // ---- shared 8-bit latched data bus (bidirectional) ---------------------
    inout  wire [7:0]  io_dbus,      // balls 42 41 56 54 51 48 55 49

    // ---- trigger sniffs: FPGA drives, Pico samples -------------------------
    //      Driven INVERTED: wire 1 = line asserted, idle 0 (header: POLARITY).
    output wire        o_bapr,       // /BAPR   ball 15   Pico GPIO20
    output wire        o_bioxe,      // /BIOXE  ball 16   Pico GPIO21
    output wire        o_bdap,       // /BDAP   ball 76   Pico GPIO22
    output wire        o_bdry_in,    // /BDRY   ball 86   Pico GPIO23

    // ---- slow sniffs: FPGA drives, Pico samples ----------------------------
    //      Driven INVERTED: wire 1 = line asserted, idle 0 (header: POLARITY).
    output wire        o_bmem,       // /BMEM     ball 17   Pico GPIO33
    output wire        o_binack,     // /BINACK   ball 18   Pico GPIO34
    output wire        o_bmcl,       // /BMCL     ball 26   Pico GPIO35
    output wire        o_binput,     // /BINPUT   ball 29   Pico GPIO36
    output wire        o_ingrant,    // /INGRANT  ball 19   Pico GPIO37
    output wire        o_inident,    // /INIDENT  ball 20   Pico GPIO38
    output wire        o_berror,     // /BERROR   ball 85   Pico GPIO39  (added 2026-12-02)

    // ---- latch control: Pico drives, FPGA reads ----------------------------
    input  wire        i_oe_in0,     // /OE_IN_0  (input 574 slice 0->DBUS)  ball 73
    input  wire        i_oe_in1,     // /OE_IN_1  ball 74
    input  wire        i_oe_in2,     // /OE_IN_2  ball 75
    input  wire        i_le_out0,    // LE_OUT_0  (latch DBUS->outbound slice 0)  ball 77
    input  wire        i_le_out1,    // LE_OUT_1  ball 27
    input  wire        i_le_out2,    // LE_OUT_2  ball 28
    input  wire        i_bd_oe_bus,  // /BD_OE_BUS (245 master OE onto the ND bus) ball 25
    input  wire        i_le_int,     // LE_INT  (4th latch: strobe the interrupt/config mask)  ball 30, Pico GPIO3
    input  wire        i_oe_int,     // /OE_INT (latch output enable: 1 = all BINT released)   ball 80, Pico GPIO40

    // ---- control drives: Pico drives, FPGA reads ---------------------------
    //      NOT inverted: 0 = the Pico asserts the line, 1 = released.
    input  wire        i_bapr_out,   // /BAPR_OUT   (DMA address strobe)  ball 31
    input  wire        i_bdry_out,   // /BDRY_OUT   (slave response)      ball 72
    input  wire        i_binput_out, // /BINPUT_OUT ball 71
    input  wire        i_bdap_out,   // /BDAP_OUT   ball 53
    input  wire        i_breq_out    // /BREQ_OUT   (bus request)         ball 52

    // ---- INTERRUPTS are LATCHED, not individual pins -----------------------
    //      BINT10..13 come from the interrupt/config latch below (loaded from DBUS
    //      on LE_INT), NOT from 4 dedicated ports. That freed balls 79, 80 and 85:
    //      85 now carries BERROR, 79 is the onboard LED, 80 carries /OE_INT.
    // ---- Daisy-chain OE (/OE_DAISY_GRANT/_IDENT, PCB GPIO46/47): NOT wired ---
    //      a single-card rig has no downstream slot to test the daisy against;
    //      2 of the freed balls could carry it if wanted. See docs/design/TANG-RIG-PIN-BUDGET.STALE.md in git history.
);

    // ========================================================================
    // Emulated ND bus (placeholder). On the real rig these come from / go to
    // the ND-120 CPU + bus RTL in the nd-120 repo. Here they are stubbed so the latch layer
    // can be exercised by nd_bus_gpio.c alone.  TODO(cpu): replace with the real
    // bus once this top is wired into the nd-120 core (deferred).
    // ------------------------------------------------------------------------
    wire [23:0] emu_bd;      // 24-bit ND bus data the Pico wants to READ, as the
                             // bus LEVEL (BD is not inverted on the card)
    // TODO(cpu): drive emu_bd, the sniff levels, and consume the Pico's outbound
    //            word (emu_bd_out) + control (BREQ/BINT/...) from the CPU model.
    assign emu_bd = 24'h000000;    // placeholder pattern

    // ========================================================================
    // INPUT latches (3x 74LVC574 modelled): present one captured 8-bit slice of
    // the 24-bit emulated bus onto io_dbus when the Pico asserts its /OE_IN.
    // /OE is active-low: a LOW enables that slice's output.
    // ------------------------------------------------------------------------
    wire dbus_drive_en = (~i_oe_in0) | (~i_oe_in1) | (~i_oe_in2);
    reg  [7:0] dbus_slice;
    always @(*) begin
        // exactly one /OE should be low at a time (firmware guarantees it);
        // priority-encode defensively.
        if      (~i_oe_in0) dbus_slice = emu_bd[7:0];
        else if (~i_oe_in1) dbus_slice = emu_bd[15:8];
        else if (~i_oe_in2) dbus_slice = emu_bd[23:16];
        else                dbus_slice = 8'h00;
    end

    // ========================================================================
    // OUTPUT latches (3x 74LVC574 modelled): capture io_dbus into an outbound
    // 24-bit word when the Pico pulses LE_OUT. The /BD_OE_BUS enable then drives
    // that word back onto the emulated ND bus (to CPU / memory).
    //
    // TODO(hw): LE edge polarity is an OPEN hardware question (Phase E Q2 /
    // TANG-RIG.md (was TANG-LATCH-EMULATION.md)). Modelled here as RISING-edge transparent-to-hold
    // like a real '574; confirm against nd_bus_gpio.c's pulse and the datasheet.
    // ------------------------------------------------------------------------
    reg [23:0] emu_bd_out;
    always @(posedge i_le_out0 or negedge rst_n)
        if (!rst_n) emu_bd_out[7:0]   <= 8'h00; else emu_bd_out[7:0]   <= io_dbus;
    always @(posedge i_le_out1 or negedge rst_n)
        if (!rst_n) emu_bd_out[15:8]  <= 8'h00; else emu_bd_out[15:8]  <= io_dbus;
    always @(posedge i_le_out2 or negedge rst_n)
        if (!rst_n) emu_bd_out[23:16] <= 8'h00; else emu_bd_out[23:16] <= io_dbus;
    // TODO(cpu): when (~i_bd_oe_bus), drive emu_bd_out onto the emulated ND bus.

    // ========================================================================
    // INTERRUPT / CONFIG LATCH (the 4th latch): on LE_INT the Pico presents the
    // 4-bit interrupt mask on DBUS[3:0] (bit n = assert level 10+n; logical
    // intent, 1 = assert). Capture it; the emulated CPU's active-low BINT10..13
    // are the inverse. This is how interrupts reach the CPU instead of 4 pins.
    // DBUS byte layout: PIO-BUS-ENGINE.md (was PIO-BUS-ARBITER.md) 2a (interrupt/config-latch byte).
    // ------------------------------------------------------------------------
    reg  [3:0] int_mask;                         // {BINT13,BINT12,BINT11,BINT10}
    always @(posedge i_le_int or negedge rst_n)
        if (!rst_n) int_mask <= 4'b0000; else int_mask <= io_dbus[3:0];
    // /OE_INT high (Pico in reset, R11 pull-up on the card): outputs off, all
    // released - covers the LE_INT edge the GPIO3 2.2 k pull-up makes at reset.
    wire [3:0] emu_bint_n = i_oe_int ? 4'b1111 : ~int_mask;   // active-low to the CPU
    // TODO(cpu): wire emu_bint_n to the ND-120 core's interrupt inputs (10..13).

    // ========================================================================
    // Bidirectional DBUS: FPGA drives the selected input-latch slice ONLY while
    // an /OE_IN is asserted; otherwise high-Z so the Pico may drive it.
    // ------------------------------------------------------------------------
    assign io_dbus = dbus_drive_en ? dbus_slice : 8'bZ;

    // ========================================================================
    // The ND bus control lines the card receives, AS THEY ARE ON THE BUS: active
    // low, 1 = released (idle), 0 = asserted. Placeholders: nobody drives the
    // emulated bus yet, so every line is released.
    // TODO(cpu): replace each constant with that line of the emulated ND bus -
    // the merged wired-AND line, with the Pico's own i_*_out already joined in.
    // ------------------------------------------------------------------------
    wire emu_bapr_n    = 1'b1;
    wire emu_bioxe_n   = 1'b1;
    wire emu_bdap_n    = 1'b1;
    wire emu_bdry_n    = 1'b1;
    wire emu_bmem_n    = 1'b1;
    wire emu_binack_n  = 1'b1;
    wire emu_bmcl_n    = 1'b1;
    wire emu_binput_n  = 1'b1;
    wire emu_ingrant_n = 1'b1;
    wire emu_inident_n = 1'b1;
    wire emu_berror_n  = 1'b1;

    // ========================================================================
    // Sniffs the Pico samples. On the card a 74LVC14A INVERTER sits between each
    // of these bus lines and its pin, and the firmware reads 1 = ASSERTED
    // (nd_bus_gpio.c trig_active(), nd_bus_engine.pio). So every sniff is the
    // INVERSE of its bus line: on an idle bus all eleven wires are 0.
    // Do not "simplify" these to the bus level: with 1 on an idle wire the
    // firmware sees that line asserted.
    // ------------------------------------------------------------------------
    assign o_bapr    = ~emu_bapr_n;
    assign o_bioxe   = ~emu_bioxe_n;
    assign o_bdap    = ~emu_bdap_n;
    assign o_bdry_in = ~emu_bdry_n;
    assign o_bmem    = ~emu_bmem_n;
    assign o_binack  = ~emu_binack_n;
    assign o_bmcl    = ~emu_bmcl_n;
    assign o_binput  = ~emu_binput_n;
    assign o_ingrant = ~emu_ingrant_n;
    assign o_inident = ~emu_inident_n;
    assign o_berror  = ~emu_berror_n;   // a bus timeout: a RISING edge on this wire

    // ========================================================================
    // Pico-driven control the CPU model must observe (BREQ, the DMA master
    // strobes, the latched interrupt mask). Collected here; TODO(cpu): feed into
    // the emulated bus.
    // ------------------------------------------------------------------------
    // (intentionally unused in the skeleton; keeps the ports/regs live)
    wire _unused_ctrl = &{ emu_bint_n, i_le_int, i_oe_int,
                           i_bapr_out, i_bdry_out, i_binput_out, i_bdap_out,
                           i_breq_out, i_bd_oe_bus, clk, 1'b0 };

endmodule

`default_nettype wire
