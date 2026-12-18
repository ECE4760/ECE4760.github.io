"""Exercise the actual C classifier/physics, replay recorded throws, render actual UI calls.
Build the native library with python3 tests/preview_bowling.py first.
"""
import csv
import ctypes as C
import json
import math
import random
from pathlib import Path
import sys
import unittest

ROOT=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT/'tools'))
from train_bowling import extract, CATEGORIES

F3=C.c_float*3
class Features(C.Structure):
    _fields_=[('count',C.c_uint),('peak',C.c_float),('low',F3),('high',F3),('integral',F3),('sum_a',F3),('previous_g',F3),('previous_t',C.c_float)]
class Shot(C.Structure):
    _fields_=[('label',C.c_int),('power',C.c_float),('hook',C.c_float),('certainty',C.c_float),('peak',C.c_float),('features',C.c_float*13)]
class Tuning(C.Structure):
    _fields_=[(k,C.c_float) for k in ['start_x','aim_deg','speed_gain','hook_gain','friction','hook_start','randomness']]
class Point(C.Structure):
    _fields_=[(k,C.c_float) for k in ['x','y','t']]
class PinFrame(C.Structure):
    _fields_=[('t',C.c_float),('x',C.c_float*10),('y',C.c_float*10),('down',C.c_uint)]
class PathResult(C.Structure):
    _fields_=[('points',Point*1600),('count',C.c_uint),('pin',C.c_int),('gutter',C.c_bool),('stopped',C.c_bool),('speed',C.c_float),('hook_accel',C.c_float),('pins',PinFrame*48),('pin_frames',C.c_uint),('knocked',C.c_uint),('duration',C.c_float),('standing',C.c_uint)]

class Game(C.Structure):
    _fields_=[('rolls',(C.c_int*3)*10),('cumulative',C.c_int*10),
              ('frame',C.c_uint),('ball',C.c_uint),('standing',C.c_uint),('total',C.c_uint),
              ('over',C.c_bool),('initialized',C.c_bool)]

lib=C.CDLL(str(ROOT/'build/bowling_native.dll'))
lib.bowl_defaults.restype=Tuning
lib.bowl_features_reset.argtypes=[C.POINTER(Features)]
lib.bowl_features_add.argtypes=[C.POINTER(Features),F3,F3,C.c_float]
lib.bowl_classify.argtypes=[C.POINTER(Features),C.POINTER(Shot)];lib.bowl_classify.restype=C.c_bool
lib.bowl_simulate.argtypes=[C.POINTER(Shot),C.POINTER(Tuning),C.c_uint,C.POINTER(PathResult)]
lib.bowl_set.argtypes=[C.POINTER(Tuning),C.c_char_p,C.c_float];lib.bowl_set.restype=C.c_bool
lib.test_render.argtypes=[C.POINTER(Shot),C.POINTER(Tuning),C.c_uint,C.c_float]
lib.test_render.restype=C.POINTER(C.c_ubyte)

lib.bowl_game_reset.argtypes=[C.POINTER(Game)]
lib.bowl_game_record.argtypes=[C.POINTER(Game),C.c_uint];lib.bowl_game_record.restype=C.c_bool
lib.bowl_simulate_rack.argtypes=[C.POINTER(Shot),C.POINTER(Tuning),C.c_uint,C.c_uint,C.POINTER(PathResult)]
def game_new():
    g=Game();lib.bowl_game_reset(C.byref(g));return g
def game_roll(g,n):
    bits=[i for i in range(10) if g.standing&(1<<i)]
    if n>len(bits):raise AssertionError('More pins than standing')
    assert lib.bowl_game_record(C.byref(g),sum(1<<i for i in bits[:n]))


def classify(rows):
    f=Features();lib.bowl_features_reset(C.byref(f))
    for r in rows:
        if r['phase']!='motion':continue
        a=F3(*(float(r['corrected_'+k]) for k in ['ax_mps2','ay_mps2','az_mps2']))
        g=F3(*(float(r['corrected_'+k]) for k in ['gx_rads','gy_rads','gz_rads']))
        lib.bowl_features_add(C.byref(f),a,g,int(r['elapsed_us'])/1e6)
    result=Shot();ok=lib.bowl_classify(C.byref(f),C.byref(result))
    return ok,result

def simulate(shot,tuning=None,seed=42):
    tuning=tuning or lib.bowl_defaults();result=PathResult()
    lib.bowl_simulate(C.byref(shot),C.byref(tuning),seed,C.byref(result))
    return result

class BowlingTests(unittest.TestCase):
    def test_aiming_and_selection_preserve_scene_and_match_full_render(self):
        lib.test_ui_updates_preserve_scene.argtypes=[C.c_int,C.c_int]
        for view,variant in ((0,0),(2,0),(7,0),(6,0),(6,1),(3,0),(4,0),(3,1),(4,1)):
            with self.subTest(view=view,variant=variant):
                self.assertEqual(lib.test_ui_updates_preserve_scene(view,variant),0)

    def test_live_capture_updates_do_not_repaint_scenery(self):
        lib.test_capture_text_updates_preserve_scene.argtypes=[C.c_int,C.c_bool]
        for view in (1,3,4,6):
            with self.subTest(view=view):
                self.assertEqual(lib.test_capture_text_updates_preserve_scene(view,False),0)
        self.assertEqual(lib.test_capture_text_updates_preserve_scene(6,True),0)

    def test_five_player_complete_matches(self):
        self.assertEqual(lib.test_multiplayer_complete_matches(),0)
    def test_multiplayer_all_games_and_counts(self):
        self.assertEqual(lib.test_multiplayer(),0)
    def test_multiplayer_bowling_tenth_frame(self):
        self.assertEqual(lib.test_multiplayer_bowling_tenth(),0)
    def test_tuning_result_redraws_only_on_changes(self):
        lib.test_render_redraws.argtypes=[C.c_int,C.c_bool]
        lib.test_render_redraws.restype=C.c_uint
        # Two seconds of frame signals: a static result needs one draw, an
        # moving the selected control preserves it, and normal bowling redraws its header
        # only at the start/end while animating the scene at every frame.
        self.assertEqual(lib.test_render_redraws(6,False),1)
        self.assertEqual(lib.test_render_redraws(6,True),1)
        self.assertEqual(lib.test_render_redraws(1,False),2)
        self.assertEqual(lib.test_render_scene_draws(),2)

    def test_bowling_animation_matches_full_redraw(self):
        self.assertEqual(lib.test_animation_matches_full_frame(),0)

    def test_aiming_does_not_clear_screen_or_repaint_pins(self):
        self.assertEqual(lib.test_aiming_preserves_alley(),0)

    def test_incremental_aim_and_roll_frames_match_full_render(self):
        self.assertEqual(lib.test_bowling_incremental_frames(),0)

    def test_pin_overview_tracks_playback_and_preserves_leave(self):
        self.assertEqual(lib.test_pin_overview_playback(),0)

    def test_result_prioritizes_pins_over_late_gutter(self):
        lib.bowling_path_result.argtypes=[C.POINTER(PathResult)]
        lib.bowling_path_result.restype=C.c_char_p
        p=PathResult(pin=0,gutter=True,knocked=10)
        self.assertIn(b'STRIKE',lib.bowling_path_result(C.byref(p)))
        p.knocked=3
        self.assertIn(b'PINS DOWN',lib.bowling_path_result(C.byref(p)))
        p.knocked=0
        self.assertNotIn(b'GUTTER',lib.bowling_path_result(C.byref(p)))
        p.pin=-1
        self.assertIn(b'GUTTER',lib.bowling_path_result(C.byref(p)))

    def test_rotated_controller_matches_training(self):
        self.assertEqual(lib.test_controller_orientation(),0)
    def test_live_tuning_without_scoring(self):
        self.assertEqual(lib.test_tuning_flow(),0)

    def test_game_known_scores(self):
        for rolls,expected in [([10]*12,300),([5,5]*10+[5],150),([9,0]*10,90),([0]*20,0),
                               ([10,7,3,9,0,10,0,8,8,2,0,6,10,10,10,8,1],167)]:
            g=game_new()
            for n in rolls:game_roll(g,n)
            self.assertTrue(g.over);self.assertEqual(g.total,expected)
            self.assertEqual(g.cumulative[9],expected)
            before=bytes(g)
            self.assertFalse(lib.bowl_game_record(C.byref(g),0))
            self.assertEqual(bytes(g),before)

    def test_game_pending_bonuses_and_standing_pins(self):
        g=game_new();game_roll(g,10)
        self.assertEqual(g.cumulative[0],-1);self.assertEqual(g.frame,1)
        game_roll(g,3)
        self.assertEqual(g.cumulative[0],-1);self.assertEqual(g.standing.bit_count(),7)
        before=bytes(g)
        self.assertFalse(lib.bowl_game_record(C.byref(g),1)) # already knocked down
        self.assertEqual(bytes(g),before)
        game_roll(g,4)
        self.assertEqual(list(g.cumulative)[:2],[17,24]);self.assertEqual(g.standing,1023)
        self.assertEqual((g.frame,g.ball),(2,0))
        g=game_new();game_roll(g,7);game_roll(g,3)
        self.assertEqual(g.cumulative[0],-1)
        game_roll(g,4);self.assertEqual(g.cumulative[0],14)

    def test_tenth_frame_bonus_racks(self):
        for rolls,racks,expected in [([10,7,3],[10,3,0],20),([10,7,2],[10,3,1],19),
                                    ([10,10,10],[10,10,0],30),([7,3,10],[3,10,0],20),
                                    ([7,2],[3,1],9),([10,0,10],[10,10,0],20)]:
            g=game_new()
            for _ in range(18):game_roll(g,0)
            for i,n in enumerate(rolls):
                game_roll(g,n)
                self.assertEqual(g.standing.bit_count(),racks[i])
                self.assertEqual(g.over,i==len(rolls)-1)
            self.assertEqual(g.total,expected)

    def test_sparse_rack_physics(self):
        for mask in (0,1,1<<6,(1<<8)|(1<<9)):
            p=PathResult();shot=Shot(power=.5);t=lib.bowl_defaults()
            lib.bowl_simulate_rack(C.byref(shot),C.byref(t),42,mask,C.byref(p))
            self.assertEqual(p.standing,mask)
            self.assertLessEqual(p.knocked,mask.bit_count())
            if p.pin>=0:self.assertTrue(mask&(1<<p.pin))
            for f in p.pins[:p.pin_frames]:self.assertEqual(f.down&~mask,0)
        p=PathResult();shot=Shot(power=.5);t=lib.bowl_defaults()
        lib.bowl_simulate_rack(C.byref(shot),C.byref(t),42,1,C.byref(p))
        self.assertEqual(p.knocked,1)

    def test_random_complete_games(self):
        rng=random.Random(4760)
        for _ in range(500):
            g=game_new();rolls=[]
            while not g.over:
                n=rng.randrange(g.standing.bit_count()+1);rolls.append(n);game_roll(g,n)
                self.assertLessEqual(len(rolls),21)
            # Independent conventional flat-roll scoring, including fill balls.
            cursor=0;score=0
            for frame in range(10):
                if rolls[cursor]==10:score+=10+rolls[cursor+1]+rolls[cursor+2];cursor+=1
                else:
                    pins=rolls[cursor]+rolls[cursor+1]
                    score+=pins+(rolls[cursor+2] if pins==10 else 0);cursor+=2
                self.assertEqual(g.cumulative[frame],score)
            self.assertEqual(g.total,score)

    def test_match_command_flow(self):
        self.assertEqual(lib.test_match_flow(),0)

    def test_joystick_menu_and_button(self):
        self.assertEqual(lib.test_joystick_menu(),0)

    def test_joystick_position_and_capture_lock(self):
        lib.test_joystick.argtypes=[C.c_uint,C.c_int,C.c_float,C.c_uint]
        lib.test_joystick.restype=C.c_float
        move=lib.test_joystick
        self.assertAlmostEqual(move(2200,1,.5,100),.5)
        self.assertGreater(move(0,1,0,50),0)
        self.assertLess(move(4095,1,0,50),0)
        self.assertAlmostEqual(move(0,1,0,1000),0.765,places=5)
        self.assertAlmostEqual(move(4095,1,0,1000),-0.765,places=5)
        for state in [0,2,3,4,5,7]:
            self.assertAlmostEqual(move(4095,state,.4,100),.4,places=5)

    def test_straight_and_first_pin(self):
        p=simulate(Shot(power=.5,hook=0))
        self.assertEqual(p.pin,0)
        self.assertFalse(p.gutter)
        self.assertGreater(p.points[p.count-1].y,17.0)
        self.assertGreater(p.knocked,1)
        self.assertGreater(p.duration,p.points[p.count-1].t)
        self.assertGreater(p.pin_frames,1)

    def test_long_lane_travel_and_aim(self):
        shot=Shot(power=.5)
        straight=simulate(shot)
        self.assertGreater(straight.pins[0].t,3.0)
        self.assertAlmostEqual(straight.pins[0].y[0],16.2,places=4)
        tuning=lib.bowl_defaults();tuning.aim_deg=6
        angled=simulate(shot,tuning)
        self.assertTrue(angled.gutter)
        self.assertEqual(angled.knocked,0)

    def test_pin_chain_and_settling(self):
        p=simulate(Shot(power=.5))
        first=p.pins[0];last=p.pins[p.pin_frames-1]
        self.assertAlmostEqual(first.t,p.points[next(i for i in range(p.count) if p.points[i].y>=15.8959)].t,places=3)
        self.assertEqual(first.down,0)
        # Both second-row pins are outside the incoming ball's center line;
        # they must receive momentum through the rack rather than a scripted score.
        self.assertTrue(last.down & (1<<1))
        self.assertTrue(last.down & (1<<2))
        self.assertEqual(p.knocked,last.down.bit_count())
        self.assertLessEqual(p.pin_frames,48)
        self.assertAlmostEqual(last.t,p.duration,places=5)
        for f in range(1,p.pin_frames):
            a,b=p.pins[f-1],p.pins[f]
            self.assertGreater(b.t,a.t)
            self.assertEqual(a.down & b.down,a.down)
            self.assertTrue(all(math.isfinite(v) for v in [*b.x,*b.y]))
        self.assertGreater(abs(last.x[1]-first.x[1]),.1)

    def test_collision_sweep_bounds_and_determinism(self):
        for power in (0,.5,1):
            for start in (-.765,-.6,0,.6,.765):
                for aim in (-10,0,10):
                    t=lib.bowl_defaults();t.start_x=start;t.aim_deg=aim;t.speed_gain=2
                    shot=Shot(power=power)
                    p=simulate(shot,t)
                    self.assertEqual(bytes(p),bytes(simulate(shot,t)))
                    self.assertGreater(p.count,1);self.assertLess(p.count,1600)
                    self.assertLessEqual(p.knocked,10)
                    self.assertTrue(all(math.isfinite(q.x+q.y+q.t) for q in p.points[:p.count]))
                    self.assertTrue(all(abs(q.x)<=0.7851 for q in p.points[:p.count]))
                    self.assertTrue(all(p.points[i].t>p.points[i-1].t for i in range(1,p.count)))
                    if p.pin<0:self.assertEqual(p.knocked,0)
        t=lib.bowl_defaults();t.start_x=.765;t.aim_deg=10
        gutter=simulate(Shot(power=1),t)
        self.assertTrue(gutter.gutter);self.assertEqual(gutter.knocked,0)

    def test_hook_sign_and_symmetry(self):
        left=simulate(Shot(power=.4,hook=-1));right=simulate(Shot(power=.4,hook=1))
        self.assertLess(left.points[left.count-1].x,0)
        self.assertGreater(right.points[right.count-1].x,0)
        # Unchanged approach is mirror symmetric; collision solver order can
        # break exact symmetry once several pins contact simultaneously.
        for i in range(min(left.count,right.count)):
            if left.points[i].y>15.8 or right.points[i].y>15.8:break
            self.assertAlmostEqual(left.points[i].x,-right.points[i].x,places=5)

    def test_hook_distance_and_zero_hook(self):
        t=lib.bowl_defaults();t.hook_start=9
        early=simulate(Shot(power=.5,hook=.6),t)
        self.assertTrue(all(abs(q.x)<1e-6 for q in early.points[:early.count] if q.y<=9))
        self.assertTrue(any(q.x>.01 for q in early.points[:early.count] if q.y>11))
        t.hook_start=13
        late=simulate(Shot(power=.5,hook=.6),t)
        self.assertTrue(all(abs(q.x)<1e-6 for q in late.points[:late.count] if q.y<=13))
        self.assertNotEqual(bytes(early),bytes(late))
        a=simulate(Shot(power=.5,hook=0),t);t.hook_start=9
        self.assertEqual(bytes(a),bytes(simulate(Shot(power=.5,hook=0),t)))

    def test_center_split_and_pocket_carry(self):
        t=lib.bowl_defaults();self.assertEqual(t.randomness,0)
        center=simulate(Shot(power=.5),t)
        down=center.pins[center.pin_frames-1].down
        self.assertEqual(center.knocked,6)
        self.assertTrue(down&1)  # head pin down
        self.assertFalse(down&(1<<6));self.assertFalse(down&(1<<9))  # both corners remain
        for seed in [1,9,999]:self.assertEqual(bytes(center),bytes(simulate(Shot(power=.5),t,seed)))
        t.start_x=.4;t.aim_deg=2
        pocket=simulate(Shot(power=.5,hook=-.9),t)
        self.assertEqual(pocket.knocked,10)
        t.start_x=-.4;t.aim_deg=-2
        mirrored=simulate(Shot(power=.5,hook=.9),t)
        self.assertEqual(mirrored.knocked,10)
        # This is collision carry: removing rack members cannot knock absent pins down.
        sparse=PathResult();shot=Shot(power=.5,hook=.9)
        lib.bowl_simulate_rack(C.byref(shot),C.byref(t),42,1,C.byref(sparse))
        self.assertLessEqual(sparse.knocked,1)

    def test_hook_finishes_in_straight_roll(self):
        t=lib.bowl_defaults();t.hook_gain=.5;t.start_x=-.3;t.hook_start=9
        p=simulate(Shot(power=.5,hook=.3),t)
        angles=[]
        for a,b in zip(p.points[:p.count-1],p.points[1:p.count]):
            if a.y>13.1 and b.y<15.5:angles.append(math.atan2(b.x-a.x,b.y-a.y))
        self.assertGreater(len(angles),5)
        self.assertLess(max(angles)-min(angles),.0001)

    def test_speed_gain_and_gutter(self):
        slow=simulate(Shot(power=0));fast=simulate(Shot(power=1))
        self.assertGreater(slow.points[slow.count-1].t,fast.points[fast.count-1].t)
        t=lib.bowl_defaults();t.start_x=.765;t.aim_deg=10
        p=simulate(Shot(power=.5),t)
        self.assertTrue(p.gutter);self.assertEqual(p.pin,-1)
        self.assertAlmostEqual(p.points[p.count-1].x,0.785,places=5)

    def test_randomness_and_tuning_bounds(self):
        shot=Shot(power=.5,hook=.5);t=lib.bowl_defaults()
        a=simulate(shot,t,1);b=simulate(shot,t,2)
        self.assertEqual(bytes(a),bytes(b))
        t.randomness=1
        a=simulate(shot,t,1);b=simulate(shot,t,1234567)
        self.assertNotEqual(bytes(a),bytes(b));self.assertEqual(bytes(a),bytes(simulate(shot,t,1)))
        for key,value in [(b'aim_deg',float('nan')),(b'speed_gain',0),(b'hook_start',16),(b'unknown',1)]:
            self.assertFalse(lib.bowl_set(C.byref(t),key,value))

    def test_short_held_gesture_and_minimum_length(self):
        f=Features();lib.bowl_features_reset(C.byref(f));shot=Shot()
        for i in range(19):lib.bowl_features_add(C.byref(f),F3(4,3,13),F3(1,2,3),i*.01)
        self.assertFalse(lib.bowl_classify(C.byref(f),C.byref(shot)))
        lib.bowl_features_add(C.byref(f),F3(4,3,13),F3(1,2,3),.19)
        self.assertTrue(lib.bowl_classify(C.byref(f),C.byref(shot)))

    def test_stationary_rejected(self):
        f=Features();lib.bowl_features_reset(C.byref(f))
        for i in range(200):lib.bowl_features_add(C.byref(f),F3(0,0,9.80665),F3(0,0,0),.5+i*.01)
        shot=Shot();self.assertFalse(lib.bowl_classify(C.byref(f),C.byref(shot)))

    def test_recorded_feature_parity_and_paths(self):
        groups={}
        if not (ROOT/'data/bowling.csv').exists():
            self.skipTest('Recorded training CSV is not present in this checkout')
        with (ROOT/'data/bowling.csv').open(newline='') as f:
            for r in csv.DictReader(f):groups.setdefault(r['trial_id'],[]).append(r)
        model=json.loads((ROOT/'training/bowling_wireless_model_report.json').read_text())
        representatives={};summary=[]
        for rows in groups.values():
            ok,shot=classify(rows);self.assertTrue(ok)
            reference=extract(rows)
            for a,b in zip(shot.features,reference):self.assertAlmostEqual(a,b,delta=2e-4)
            distances=[sum(((a-b)/s)**2 for a,b,s in zip(reference,center,model['scale']))/13 for center in model['centers']]
            self.assertEqual(shot.label,min(range(5),key=lambda i:distances[i]))
            p=simulate(shot);self.assertGreater(p.count,1);self.assertLess(p.count,1600)
            self.assertTrue(all(math.isfinite(p.points[i].x+p.points[i].y+p.points[i].t) for i in range(p.count)))
            self.assertTrue(all(p.points[i].t>p.points[i-1].t for i in range(1,p.count)))
            self.assertTrue(all(abs(p.points[i].x)<=0.78501 for i in range(p.count)))
            label=rows[0]['throw_category'];representatives.setdefault(label,shot)
            summary.append(dict(trial=rows[0]['trial_number'],label=label,prediction=CATEGORIES[shot.label],power=shot.power,hook=shot.hook,first_pin=p.pin+1,end_x=p.points[p.count-1].x))
        (ROOT/'build/bowling_replay_check.json').write_text(json.dumps(summary,indent=2))
        # Native firmware rendering into a stubbed VGA pixel buffer; no hardware timing claim.
        from PIL import Image
        palette=[(0,0,0),(0,85,0),(0,170,0),(0,255,0),(0,0,128),(0,85,255),(0,170,255),(0,255,255),(255,0,0),(255,85,0),(255,170,0),(255,255,0),(255,0,255),(255,85,255),(255,170,255),(255,255,255)]
        tuning=lib.bowl_defaults()
        for name in ['straight_normal','hook_left','hook_right']:
            pixels=lib.test_render(C.byref(representatives[name]),C.byref(tuning),42,20)
            image=Image.frombytes('P',(640,480),C.string_at(pixels,640*480));image.putpalette([v for c in palette for v in c]+[0]*(768-48))
            image.convert('RGB').save(ROOT/'build'/f'bowling_preview_{name}.png')

if __name__=='__main__':unittest.main()
