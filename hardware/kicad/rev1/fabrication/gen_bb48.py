import os

# Paths are relative to this script so the project works wherever it is checked out
# (it is part of the LOKI repo at hardware/kicad/controller/).
_proj = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

out_sym = os.path.join(_proj, "symbols", "Olimex_RP2350_PICO2_BB48.kicad_sym")
out_fp_dir = os.path.join(_proj, "footprints", "Olimex_BB48.pretty")
os.makedirs(out_fp_dir, exist_ok=True)

pins = [
    ( 1, "+3V3",                "power_in"),
    ( 2, "GND",                 "power_in"),
    ( 3, "~{3V3_EN}",           "input"),
    ( 4, "GPIO0/UART0_TX",      "bidirectional"),
    ( 5, "GPIO1/UART0_RX",      "bidirectional"),
    ( 6, "GPIO2/I2C1_SDA",      "bidirectional"),
    ( 7, "GPIO3/I2C1_SCL",      "bidirectional"),
    ( 8, "GPIO4/SPI0_RX",       "bidirectional"),
    ( 9, "GPIO5/SPI0_CSn",      "bidirectional"),
    (10, "GPIO6/SPI0_SCK",      "bidirectional"),
    (11, "GPIO7/SPI0_TX",       "bidirectional"),
    (12, "GPIO8/QMI_CS1n",      "bidirectional"),
    (13, "GPIO9/SPI1_CSn",      "bidirectional"),
    (14, "GPIO10/SPI1_SCK/SD_CLK","bidirectional"),
    (15, "GPIO11/SPI1_TX/SD_CMD","bidirectional"),
    (16, "GPIO12",              "bidirectional"),
    (17, "GPIO13",              "bidirectional"),
    (18, "GPIO14",              "bidirectional"),
    (19, "GPIO15",              "bidirectional"),
    (20, "GPIO16",              "bidirectional"),
    (21, "GPIO17",              "bidirectional"),
    (22, "GPIO18",              "bidirectional"),
    (23, "GPIO19",              "bidirectional"),
    (24, "GPIO20",              "bidirectional"),
    (25, "GPIO21",              "bidirectional"),
    (26, "GPIO22",              "bidirectional"),
    (27, "GPIO23",              "bidirectional"),
    (28, "VBUS",                "power_in"),
    (29, "VSYS",                "power_in"),
    (30, "GND",                 "power_in"),
    (31, "GPIO24/SPI1_RX/SD_DAT0","bidirectional"),
    (32, "GPIO25/USER_LED",     "bidirectional"),
    (33, "GPIO26",              "bidirectional"),
    (34, "GPIO27",              "bidirectional"),
    (35, "GPIO28",              "bidirectional"),
    (36, "GPIO29",              "bidirectional"),
    (37, "GPIO30",              "bidirectional"),
    (38, "GPIO31",              "bidirectional"),
    (39, "GPIO32",              "bidirectional"),
    (40, "GPIO33",              "bidirectional"),
    (41, "GPIO34",              "bidirectional"),
    (42, "GPIO35",              "bidirectional"),
    (43, "GPIO36",              "bidirectional"),
    (44, "GPIO37",              "bidirectional"),
    (45, "GPIO38",              "bidirectional"),
    (46, "GPIO39",              "bidirectional"),
    (47, "GPIO40",              "bidirectional"),
    (48, "GPIO41",              "bidirectional"),
    (49, "GPIO42",              "bidirectional"),
    (50, "GPIO43",              "bidirectional"),
    (51, "GPIO44",              "bidirectional"),
    (52, "GPIO45",              "bidirectional"),
    (53, "GPIO46",              "bidirectional"),
    (54, "GPIO47",              "bidirectional"),
]

left_pins  = pins[:27]
right_pins = pins[27:]

body_x = 17.78
top_y    =  35.56
bottom_y = -35.56
pin_len  = 2.54
pin_step = 2.54
top_pin_y = 33.02

def pin_def(num, name, etype, x, y, orientation):
    return (
        f"    (pin {etype} line\n"
        f"      (at {x} {y} {orientation}) (length {pin_len})\n"
        f"      (name \"{name}\" (effects (font (size 1.016 1.016))))\n"
        f"      (number \"{num}\" (effects (font (size 1.016 1.016))))\n"
        f"    )"
    )

sym_pins = []
for i,(num,name,et) in enumerate(left_pins):
    y = top_pin_y - i*pin_step
    sym_pins.append(pin_def(num,name,et, -(body_x+pin_len), y, 0))
for i,(num,name,et) in enumerate(right_pins):
    y = top_pin_y - i*pin_step
    sym_pins.append(pin_def(num,name,et, +(body_x+pin_len), y, 180))

sym_body = (
    f"    (rectangle\n"
    f"      (start {-body_x} {top_y})\n"
    f"      (end   {body_x} {bottom_y})\n"
    f"      (stroke (width 0.254) (type default))\n"
    f"      (fill (type background))\n"
    f"    )"
)

sym = (
'(kicad_symbol_lib\n'
'  (version 20231120)\n'
'  (generator "kicad_symbol_editor")\n'
'  (generator_version "8.0")\n'
'  (symbol "Olimex_RP2350_PICO2_BB48"\n'
'    (pin_names (offset 0.508))\n'
'    (in_bom yes) (on_board yes)\n'
'    (property "Reference" "U" (at 0 38.1 0)\n'
'      (effects (font (size 1.27 1.27)))\n'
'    )\n'
'    (property "Value" "Olimex_RP2350_PICO2_BB48" (at 0 -38.1 0)\n'
'      (effects (font (size 1.27 1.27)))\n'
'    )\n'
'    (property "Footprint" "Olimex_BB48:PinSocket_2x27_P2.54mm_Vertical" (at 0 -41.91 0)\n'
'      (effects (font (size 1.27 1.27)) hide)\n'
'    )\n'
'    (property "Datasheet" "https://www.olimex.com/Products/MicroPython/RP2350-PICO2-BB48/" (at 0 -45.72 0)\n'
'      (effects (font (size 1.27 1.27)) hide)\n'
'    )\n'
'    (property "Description" "Olimex RP2350-PICO2-BB48 module - 54-pin breakout (2x27 @ 2.54mm, row spacing 15.24mm)" (at 0 -49.53 0)\n'
'      (effects (font (size 1.27 1.27)) hide)\n'
'    )\n'
'    (symbol "Olimex_RP2350_PICO2_BB48_0_1"\n'
+ sym_body + '\n'
'    )\n'
'    (symbol "Olimex_RP2350_PICO2_BB48_1_1"\n'
+ '\n'.join(sym_pins) + '\n'
'    )\n'
'  )\n'
')\n'
)

with open(out_sym,"w",encoding="utf-8",newline="\n") as f:
    f.write(sym)

# Footprint
def pad(num, x, y, shape="circle"):
    return (f'  (pad "{num}" thru_hole {shape} (at {x} {y}) (size 1.7 1.7) (drill 1.0)\n'
            f'    (layers "*.Cu" "*.Mask")\n'
            f'  )')

fp_pads=[]
for i in range(27):
    y = -33.02 + i*2.54
    sh = "rect" if i==0 else "circle"
    fp_pads.append(pad(i+1, -7.62, y, sh))
    fp_pads.append(pad(28+i, +7.62, y))

# Compact silkscreen pin labels (kept short to fit between the two pad rows)
silk_labels = {
    1:"+3V3", 2:"GND", 3:"EN",
    4:"G0/TX",  5:"G1/RX",  6:"G2/SDA", 7:"G3/SCL",
    8:"G4/RX",  9:"G5/CS",  10:"G6/SCK", 11:"G7/TX",
    12:"G8/QMI", 13:"G9/CS1",14:"G10/SCK1", 15:"G11/CMD",
    16:"G12", 17:"G13", 18:"G14", 19:"G15", 20:"G16", 21:"G17",
    22:"G18", 23:"G19", 24:"G20", 25:"G21", 26:"G22", 27:"G23",
    28:"VBUS", 29:"VSYS", 30:"GND",
    31:"G24/D0", 32:"G25/LED",
    33:"G26", 34:"G27", 35:"G28", 36:"G29", 37:"G30", 38:"G31",
    39:"G32", 40:"G33", 41:"G34", 42:"G35", 43:"G36", 44:"G37",
    45:"G38", 46:"G39", 47:"G40", 48:"G41", 49:"G42", 50:"G43",
    51:"G44", 52:"G45", 53:"G46", 54:"G47",
}

# Row 1 (pads 1..27 at x=-7.62): labels just inside, justified LEFT (text extends rightward)
# Row 2 (pads 28..54 at x=+7.62): labels just inside, justified RIGHT (text extends leftward)
silk_text = []
for i in range(27):
    y = -33.02 + i*2.54
    n1 = i+1
    n2 = 28+i
    lbl1 = silk_labels.get(n1, f"P{n1}")
    lbl2 = silk_labels.get(n2, f"P{n2}")
    silk_text.append(
        f'  (fp_text user "{lbl1}" (at -5.5 {y} 0) (layer "F.SilkS")\n'
        f'    (effects (font (size 0.7 0.7) (thickness 0.1)) (justify left))\n'
        f'  )'
    )
    silk_text.append(
        f'  (fp_text user "{lbl2}" (at 5.5 {y} 0) (layer "F.SilkS")\n'
        f'    (effects (font (size 0.7 0.7) (thickness 0.1)) (justify right))\n'
        f'  )'
    )

silk_x = 9.5
silk_y = 34.5
# Pin 1 marker: a filled circle on F.SilkS, just outside the left socket, aligned with pin 1 at y=-33.02
pin1_mx, pin1_my, pin1_r = -10.5, -33.02, 0.5
silk = (
    f'  (fp_line (start {-silk_x} {-silk_y}) (end {silk_x} {-silk_y}) (layer "F.SilkS") (width 0.12))\n'
    f'  (fp_line (start {silk_x} {-silk_y}) (end {silk_x} {silk_y}) (layer "F.SilkS") (width 0.12))\n'
    f'  (fp_line (start {silk_x} {silk_y}) (end {-silk_x} {silk_y}) (layer "F.SilkS") (width 0.12))\n'
    f'  (fp_line (start {-silk_x} {silk_y}) (end {-silk_x} {-silk_y}) (layer "F.SilkS") (width 0.12))\n'
    f'  (fp_circle (center {pin1_mx} {pin1_my}) (end {pin1_mx + pin1_r} {pin1_my})\n'
    f'    (stroke (width 0.12) (type solid)) (fill solid) (layer "F.SilkS"))'
)

cy_x = silk_x + 0.5
cy_y = silk_y + 0.5
courtyard = (
    f'  (fp_line (start {-cy_x} {-cy_y}) (end {cy_x} {-cy_y}) (layer "F.CrtYd") (width 0.05))\n'
    f'  (fp_line (start {cy_x} {-cy_y}) (end {cy_x} {cy_y}) (layer "F.CrtYd") (width 0.05))\n'
    f'  (fp_line (start {cy_x} {cy_y}) (end {-cy_x} {cy_y}) (layer "F.CrtYd") (width 0.05))\n'
    f'  (fp_line (start {-cy_x} {cy_y}) (end {-cy_x} {-cy_y}) (layer "F.CrtYd") (width 0.05))'
)

fab_x = silk_x - 0.2
fab_y = silk_y - 0.2
fab = (
    f'  (fp_line (start {-fab_x} {-fab_y}) (end {fab_x} {-fab_y}) (layer "F.Fab") (width 0.1))\n'
    f'  (fp_line (start {fab_x} {-fab_y}) (end {fab_x} {fab_y}) (layer "F.Fab") (width 0.1))\n'
    f'  (fp_line (start {fab_x} {fab_y}) (end {-fab_x} {fab_y}) (layer "F.Fab") (width 0.1))\n'
    f'  (fp_line (start {-fab_x} {fab_y}) (end {-fab_x} {-fab_y}) (layer "F.Fab") (width 0.1))'
)

fp = (
'(footprint "PinSocket_2x27_P2.54mm_Vertical"\n'
'  (version 20231120)\n'
'  (generator "pcbnew")\n'
'  (layer "F.Cu")\n'
'  (descr "2x27 female pin socket, 2.54mm pitch, 15.24mm row spacing - for Olimex RP2350-PICO2-BB48 module")\n'
'  (tags "connector socket 2.54 2x27 olimex bb48")\n'
'  (attr through_hole)\n'
'  (property "Reference" "REF**" (at 0 -36 0)\n'
'    (effects (font (size 1 1) (thickness 0.15)))\n'
'    (layer "F.SilkS")\n'
'  )\n'
'  (property "Value" "PinSocket_2x27_P2.54mm" (at 0 36 0)\n'
'    (effects (font (size 1 1) (thickness 0.15)))\n'
'    (layer "F.Fab")\n'
'  )\n'
+ silk + '\n'
+ fab + '\n'
+ courtyard + '\n'
+ '\n'.join(silk_text) + '\n'
+ '\n'.join(fp_pads) + '\n'
'  (model "${KICAD8_3DMODEL_DIR}/Connector_PinSocket_2.54mm.3dshapes/PinSocket_1x27_P2.54mm_Vertical.wrl"\n'
'    (offset (xyz -7.62 33.02 0))\n'
'    (scale  (xyz 1 1 1))\n'
'    (rotate (xyz 0 0 0))\n'
'  )\n'
'  (model "${KICAD8_3DMODEL_DIR}/Connector_PinSocket_2.54mm.3dshapes/PinSocket_1x27_P2.54mm_Vertical.wrl"\n'
'    (offset (xyz 7.62 33.02 0))\n'
'    (scale  (xyz 1 1 1))\n'
'    (rotate (xyz 0 0 0))\n'
'  )\n'
')\n'
)

with open(out_fp_dir + "/PinSocket_2x27_P2.54mm_Vertical.kicad_mod","w",encoding="utf-8",newline="\n") as f:
    f.write(fp)

print("OK")
print("symbol:", out_sym)
print("footprint:", out_fp_dir + "/PinSocket_2x27_P2.54mm_Vertical.kicad_mod")
