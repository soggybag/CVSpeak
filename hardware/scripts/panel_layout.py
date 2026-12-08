"""CVSpeak panel geometry for the KiCad boards (main board and front panel).
The positions come from tools/make_panel.py (the single source of truth, shared with the VCV panel).
Panel coordinates: mm from the panel's top-left corner; KiCad coordinates = panel + ORIGIN."""
import importlib.util, os

_ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
_spec = importlib.util.spec_from_file_location('make_panel', os.path.join(_ROOT, 'tools', 'make_panel.py'))
mp = importlib.util.module_from_spec(_spec); _spec.loader.exec_module(mp)

ORIGIN = (100.0, 50.0)                  # where panel (0, 0) sits on the KiCad page
PANEL_W, PANEL_H = mp.HW_PANEL_W, mp.H  # Doepfer 14 HP: 70.8 x 128.5
HOLES_X, HOLES_Y = mp.HW_HOLES_X, mp.HW_HOLES_Y
RAIL = 10.0                             # rail zones, top and bottom
BOARD = (1.4, 10.5, 69.4, 118.0)        # PCB outline in panel coords: 68 x 107.5, inside the rail zones
DISPLAY = mp.DISPLAY                    # OLED lit-area centre
FPLIB = '/Applications/KiCad/KiCad.app/Contents/SharedSupport/footprints/'

REF = {  # make_panel C++ name -> (schematic ref, footprint kind)
    'Encoder': ('SW3', 'encoder'), 'Back': ('SW1', 'button'), 'Speaking': ('D_LED1', 'led'),
    'Pitch': ('RV1', 'pot'), 'Speed': ('RV2', 'pot'), 'Formant': ('RV3', 'pot'),
    'Bend': ('RV4', 'pot'), 'Blend': ('RV5', 'pot'), 'Intonation': ('RV6', 'pot'),
    'Trig': ('J1', 'jack'), 'Reset': ('J2', 'jack'), 'Voct': ('J3', 'jack'), 'Select': ('J4', 'jack'),
    'Speed_in': ('J5', 'jack'), 'Formant_in': ('J6', 'jack'), 'Bend_in': ('J7', 'jack'), 'Carrier': ('J8', 'jack'),
    'Speak': ('SW2', 'button'), 'Eow': ('J9', 'jack'), 'Audio': ('J10', 'jack'),
}
PARTS = []   # ref, kind, label, panel x, panel y
for kind, name, x, y, label in mp.ITEMS:
    key = name + '_in' if kind == 'in' and name in ('Speed', 'Formant', 'Bend') else name
    ref, fk = REF[key]
    PARTS.append((ref, fk, label or 'SPEAKING', x, y))
PARTS.append(('DS1', 'oled', 'OLED', DISPLAY[0], DISPLAY[1]))

FOOT = {  # kind: (library path, footprint, rotation, local point that lands on the panel x/y)
    'jack': (FPLIB + 'Connector_Audio.pretty', 'Jack_3.5mm_QingPu_WQP-PJ398SM_Vertical_CircularHoles', 0, (0, 6.48)),
    'pot': (FPLIB + 'Potentiometer_THT.pretty', 'Potentiometer_Alpha_RD901F-40-00D_Single_Vertical', 90, (7.5, 2.5)),
    'button': ('CVSpeak.pretty', 'SW_Push_Round_D12mm_P5.00mm_DAIER_TSL-A064', 0, (0, 0)),
    'encoder': (FPLIB + 'Rotary_Encoder.pretty', 'RotaryEncoder_Alps_EC11E-Switch_Vertical_H20mm', 90, (7.5, 2.5)),
    'led': (FPLIB + 'LED_THT.pretty', 'LED_D3.0mm', 0, (1.27, 0)),
    'oled': ('CVSpeak.pretty', 'OLED_SH1106_1.3in_SPI_7pin', 0, (7.635, 13.70)),   # lit-area centre
}
LIBNAME = {'jack': 'Connector_Audio', 'pot': 'Potentiometer_THT', 'button': 'CVSpeak', 'encoder': 'Rotary_Encoder',
           'led': 'LED_THT', 'oled': 'CVSpeak'}
