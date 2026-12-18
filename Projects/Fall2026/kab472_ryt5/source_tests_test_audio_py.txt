import ctypes as C
import importlib.util
import json
import math
from pathlib import Path
import subprocess
import sys
import unittest
ROOT=Path(__file__).resolve().parents[1]
OUT=ROOT/'build/audio_native.dll'
subprocess.run(['cc','-shared','-O2','-I'+str(ROOT/'src'),'-I'+str(ROOT/'tests/stubs'),str(ROOT/'tests/audio_native.c'),'-o',str(OUT)],check=True)
lib=C.CDLL(str(OUT));lib.test_decode.argtypes=[C.POINTER(C.c_ubyte),C.c_uint,C.POINTER(C.c_int16)]
class AudioTests(unittest.TestCase):
    def test_timing_menu_strike_gutter_and_tuning(self):self.assertEqual(lib.test_audio_events(),0)
    def test_toss_collision_score_out_of_bounds_and_multiplayer(self):self.assertEqual(lib.test_toss_audio_events(),0)
    def test_rim_asset_impact_starts_within_twenty_ms(self):
        manifest=json.loads((ROOT/'assets/audio/manifest.json').read_text())
        item=manifest['basketball_rim']
        encoded=(ROOT/'assets/audio/basketball_rim.adpcm').read_bytes()
        source=(C.c_ubyte*len(encoded)).from_buffer_copy(encoded);out=(C.c_int16*item['samples'])()
        lib.test_decode(source,item['samples'],out)
        peak=max(abs(sample) for sample in out)
        onset=next(i for i,sample in enumerate(out) if abs(sample)>=peak*.1)
        self.assertLess(onset/item['rate'],.02)
        self.assertEqual(item['trim_start_seconds'],2.58)
    def test_asset_sizes_and_flash_budget(self):
        manifest=json.loads((ROOT/'assets/audio/manifest.json').read_text())
        self.assertEqual(set(manifest),{'theme','pins','strike','basketball_rim','basketball_swish','cup_pong_success','yeet'})
        total=0
        for name,item in manifest.items():
            data=(ROOT/'assets/audio'/f'{name}.adpcm').read_bytes()
            self.assertEqual(len(data),(item['samples']+1)//2);self.assertEqual(item['rate'],12500);total+=len(data)
        self.assertLess(total,1100000)
    def test_decoder_matches_encoder(self):
        sys.path.insert(0,str(ROOT/'tools'))
        from convert_audio import encode,STEPS,INDEX
        original=[int(24000*math.sin(i*.07)) for i in range(4000)]
        encoded=encode(original);source=(C.c_ubyte*len(encoded)).from_buffer_copy(encoded);out=(C.c_int16*len(original))()
        lib.test_decode(source,len(original),out)
        predictor=index=0
        for i,actual in enumerate(out):
            code=(encoded[i//2]>>(4*(i&1)))&15;step=STEPS[index]
            delta=(step>>3)+(step if code&4 else 0)+(step>>1 if code&2 else 0)+(step>>2 if code&1 else 0)
            predictor=max(-32768,min(32767,predictor+(-delta if code&8 else delta)))
            index=max(0,min(88,index+INDEX[code&7]));self.assertEqual(actual,predictor)
        rms=math.sqrt(sum((a-b)**2 for a,b in zip(original[100:],out[100:]))/(len(original)-100))
        self.assertLess(rms,500)
if __name__=='__main__':unittest.main()
