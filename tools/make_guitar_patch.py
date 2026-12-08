#!/usr/bin/env python3
r"""Writes the VCV Rack test patch for the Talking Guitar pedal idea (PEDAL_PLAN.md, phase 0).

Only VCV Fundamental and Core modules, plus CVSpeak:

  guitar (Audio 2, from-device 1)
    -> VCF with DRIVE (GRIT: saturation, filter wide open) -> CVSpeak CARRIER
    -> Compare (A > SENS threshold) -> Gates (retriggerable 80 ms gate) -> CVSpeak TRIG
                                                     \-> Process (20 ms slew) -> VCMixer ch 2 CV (voice gate)
    -> VCMixer ch 1 (dry)
  CVSpeak OUT -> VCMixer ch 2 (voice)
  VCMixer MIX -> Audio 2, both outputs

Port and param numbers come from the enums in VCVRack/Fundamental v2 (src/*.cpp)
and our src/CVSpeak.cpp. Usage: python3 tools/make_guitar_patch.py [out.vcv]
"""
import io, json, math, os, random, subprocess, sys, tarfile

OUT = sys.argv[1] if len(sys.argv) > 1 else os.path.expanduser(
    '~/Library/Application Support/Rack2/patches/CVSpeak Guitar Test.vcv')

rid = lambda: random.randrange(1 << 52)
modules, cables = [], []


def module(plugin, model, version, x, row, params=None, data=None):
    m = {'id': rid(), 'plugin': plugin, 'model': model, 'version': version,
         'params': [{'id': i, 'value': v} for i, v in (params or {}).items()], 'pos': [x, row]}
    if data is not None:
        m['data'] = data
    modules.append(m)
    return m['id']


def cable(out_mod, out_id, in_mod, in_id, color):
    cables.append({'id': rid(), 'outputModuleId': out_mod, 'outputId': out_id,
                   'inputModuleId': in_mod, 'inputId': in_id, 'color': color})


FUND, CORE = '2.6.4', '2.6.6'
log2 = math.log2

notes = module('Core', 'Notes', CORE, 0, 0, data={'text': (
    'CVSpeak guitar test (PEDAL_PLAN.md, phase 0)\n\n'
    '1. Audio: pick your interface. Guitar on input 1.\n'
    '   Block size 128 or lower for less delay.\n'
    '2. Play single notes, then chords.\n\n'
    'SENS = Compare\'s B knob (V). Lower = more\n'
    'sensitive. Each pick that rises from below\n'
    'it fires TRIG = next word.\n\n'
    'GRIT = VCF DRIVE. Try 0 vs full: are the\n'
    'words clearer with distortion?\n\n'
    'Gates length = hold-off / gate release.\n'
    'A re-pick while the last note still rings\n'
    'above SENS does NOT retrigger (known limit:\n'
    'the real detector is phase 1 code).\n\n'
    'VCMixer: ch 1 = dry, ch 2 = voice (gated).')})

audio = module('Core', 'AudioInterface2', CORE, 20, 0, params={0: 1.0},
               data={'audio': {'driver': 5, 'deviceName': '', 'sampleRate': 48000.0, 'blockSize': 128,
                               'inputOffset': 0, 'outputOffset': 0}, 'dcFilter': True})

# GRIT: VCF wide open (22 kHz), no resonance, drive 50% (input gain (1 + 0.5)^5 = 7.6x)
freq_max = (log2(22000 / 261.6256) + 5) / 10
vcf = module('Fundamental', 'VCF', FUND, 32, 0, params={0: freq_max, 2: 0.0, 3: 0.0, 4: 0.5, 5: 0.0, 6: 0.0})

# CVSpeak: Phrase mode, carrier only (BLEND 1)
speak = module('CVSpeak', 'CVSpeak', '2.1.0', 42, 0,
               params={0: -1.0, 1: 0.0, 2: 0.0, 3: 0.0, 4: 1.0, 5: 0.5, 6: 0.0, 7: 0.0, 8: 0.0, 9: 1.0, 10: 0.0},
               data={'mode': 'phrase', 'word': 'HELLO', 'wordIndex': 0, 'phraseIndex': 9,
                     'phrase': 'HELLO I AM A COMPUTER YOU ARE A ROBOT SAY IT AGAIN AND AGAIN',
                     'intonation': 1.0, 'chirp': 0.5, 'hardwareDisplay': False})

# Pick trigger: Compare A > B (SENS 0.3 V), then a retriggerable 80 ms gate
compare = module('Fundamental', 'Compare', FUND, 20, 1, params={0: 0.3})
gates = module('Fundamental', 'Gates', FUND, 31, 1, params={0: log2(0.08), 1: 0.0})
# Voice gate: the gate slewed at 2 ms/V (10 V in 20 ms) into the mixer's ch 2 CV
process = module('Fundamental', 'Process', FUND, 41, 1, params={0: log2(0.002), 1: 0.0})
mixer = module('Fundamental', 'VCMixer', FUND, 51, 1, params={0: 1.0, 1: 1.0, 2: 0.6, 3: 0.0, 4: 0.0})

# Audio 2 outputs 0/1 = from the device; inputs 0/1 = to the device
cable(audio, 0, vcf, 3, '#ffb437')        # guitar -> VCF IN
cable(vcf, 0, speak, 7, '#ffb437')        # VCF LPF -> CVSpeak CARRIER
cable(audio, 0, compare, 0, '#3695ef')    # guitar -> Compare A
cable(compare, 6, gates, 1, '#3695ef')    # A > B -> Gates IN
cable(gates, 4, speak, 0, '#f3374b')      # GATE -> CVSpeak TRIG
cable(gates, 4, process, 1, '#f3374b')    # GATE -> Process IN
cable(process, 4, mixer, 6, '#00b56e')    # SLEW -> VCMixer ch 2 CV
cable(audio, 0, mixer, 1, '#c9b70e')      # dry -> VCMixer ch 1
cable(speak, 0, mixer, 2, '#c91847')      # voice -> VCMixer ch 2
cable(mixer, 0, audio, 0, '#c9b70e')      # MIX -> out L
cable(mixer, 0, audio, 1, '#c9b70e')      # MIX -> out R

patch = {'version': CORE, 'zoom': 1.0, 'gridOffset': [-1.0, -0.5], 'modules': modules, 'cables': cables}

buf = io.BytesIO()
with tarfile.open(fileobj=buf, mode='w', format=tarfile.USTAR_FORMAT) as tar:
    body = json.dumps(patch, indent=2).encode()
    info = tarfile.TarInfo('patch.json'); info.size = len(body)
    tar.addfile(info, io.BytesIO(body))
    d = tarfile.TarInfo('modules'); d.type = tarfile.DIRTYPE; d.mode = 0o755
    tar.addfile(d)
os.makedirs(os.path.dirname(OUT), exist_ok=True)
subprocess.run(['zstd', '-q', '-f', '-19', '-o', OUT], input=buf.getvalue(), check=True)
print('wrote', OUT)
