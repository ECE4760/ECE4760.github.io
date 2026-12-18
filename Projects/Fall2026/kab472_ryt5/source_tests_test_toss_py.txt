"""Exercise basketball/cup pong trajectories and finite challenge scoring."""
import ctypes as C
from pathlib import Path
import math
import random
import unittest

lib=C.CDLL(str(Path(__file__).resolve().parents[1]/'build/bowling_native.dll'))
class Shot(C.Structure):
    _fields_=[('label',C.c_int),('power',C.c_float),('hook',C.c_float),
              ('certainty',C.c_float),('peak',C.c_float),('features',C.c_float*13)]
class Point(C.Structure):
    _fields_=[(name,C.c_float) for name in ('x','y','z','t')]
class PathResult(C.Structure):
    _fields_=[('points',Point*240),('count',C.c_uint),('cups_before',C.c_uint),
              ('duration',C.c_float),('cup',C.c_int),('made',C.c_bool),
              ('rim',C.c_bool),('backboard',C.c_bool),('bounced',C.c_bool),('side',C.c_bool),
              ('rim_at',C.c_float),('score_at',C.c_float),('out_at',C.c_float)]
class Game(C.Structure):
    _fields_=[('attempts',C.c_uint),('score',C.c_uint),('cups',C.c_uint),
              ('aim_x',C.c_float),('aim_y',C.c_float),('initialized',C.c_bool),('over',C.c_bool)]
lib.toss_simulate.argtypes=[C.c_bool,C.POINTER(Shot),C.c_float,C.c_float,C.c_uint,C.POINTER(PathResult)]
lib.toss_game_reset.argtypes=[C.POINTER(Game)]
lib.toss_game_record.argtypes=[C.POINTER(Game),C.c_bool,C.POINTER(PathResult)]
lib.toss_cup_position.argtypes=[C.c_uint,C.POINTER(C.c_float),C.POINTER(C.c_float)]
lib.toss_sample.argtypes=[C.POINTER(PathResult),C.c_float];lib.toss_sample.restype=Point

def simulate(basketball,power=.5,hook=0,x=0,y=0,cups=1023):
    result=PathResult()
    lib.toss_simulate(basketball,C.byref(Shot(power=power,hook=hook)),x,y,cups,C.byref(result))
    return result

class TossTests(unittest.TestCase):
    def test_center_basket_and_misses(self):
        self.assertTrue(simulate(True).made)
        self.assertFalse(simulate(True,power=0).made)
        self.assertFalse(simulate(True,x=1).made)
        self.assertTrue(simulate(True,power=.6).backboard)

    def test_basketball_yeet_requires_high_overshoot_without_return(self):
        for power in (.9,.95,1):
            p=simulate(True,power=power)
            self.assertFalse(p.made)
            self.assertGreater(p.out_at,0)
            crossed=next(q for q in p.points[:p.count] if q.t>=p.out_at)
            self.assertGreater(crossed.y,6.25)
            self.assertGreater(crossed.z-.12,4.3)
        # Low/wide misses and rim/backboard rebounds used to fire yeet at y=6.
        for kwargs in ({'power':0},{'power':.3},{'x':1},
                       {'power':.4},{'power':.45},{'power':.75},
                       {'power':.8},{'power':.85},{'power':.6}):
            with self.subTest(**kwargs):
                self.assertEqual(simulate(True,**kwargs).out_at,-1)

    def test_every_cup_can_be_targeted_and_removed(self):
        g=Game();lib.toss_game_reset(C.byref(g))
        positions=[]
        for index in range(10):
            x=C.c_float();y=C.c_float();lib.toss_cup_position(index,C.byref(x),C.byref(y))
            positions.append((x.value,y.value))
        front=min(y for x,y in positions);back=max(y for x,y in positions)
        for index,(x,y) in enumerate(positions):
            p=simulate(False,x=x/.65,y=(y-front)/(back-front),cups=g.cups)
            self.assertTrue(p.made,(index,p.cup))
            self.assertEqual(p.cup,index)
            lib.toss_game_record(C.byref(g),False,C.byref(p))
            self.assertFalse(g.cups&(1<<index))
        self.assertEqual((g.score,g.attempts,g.cups,g.over),(10,10,0,True))
        before=bytes(g);lib.toss_game_record(C.byref(g),False,C.byref(p));self.assertEqual(before,bytes(g))

    def test_missing_cups_cannot_score(self):
        self.assertTrue(simulate(False).made)
        p=simulate(False,cups=0)
        self.assertFalse(p.made);self.assertEqual(p.cup,-1)

    def test_challenges_end_at_attempt_limits(self):
        for basketball,limit in ((True,10),(False,20)):
            g=Game();lib.toss_game_reset(C.byref(g));p=PathResult(cup=-1)
            for i in range(limit):
                lib.toss_game_record(C.byref(g),basketball,C.byref(p))
                self.assertEqual(g.over,i==limit-1)
            self.assertEqual(g.attempts,limit)
            before=bytes(g);lib.toss_game_record(C.byref(g),basketball,C.byref(p));self.assertEqual(before,bytes(g))
            lib.toss_game_reset(C.byref(g));self.assertFalse(g.over);self.assertEqual(g.attempts,0)

    def test_basketball_twenty_point_challenge(self):
        g=Game();lib.toss_game_reset(C.byref(g));p=simulate(True)
        for _ in range(10):lib.toss_game_record(C.byref(g),True,C.byref(p))
        self.assertEqual((g.score,g.over),(20,True))

    def test_trajectory_sweep_is_finite_and_repeatable(self):
        rng=random.Random(4760);rim=False;bounce=False
        for basketball in (False,True):
            for _ in range(300):
                args=(basketball,rng.random(),rng.uniform(-1,1),rng.uniform(-1,1),rng.random(),rng.randrange(1024))
                p=simulate(*args);self.assertEqual(bytes(p),bytes(simulate(*args)))
                self.assertGreater(p.count,1);self.assertLessEqual(p.count,240)
                for i,q in enumerate(p.points[:p.count]):
                    self.assertTrue(all(math.isfinite(getattr(q,n)) for n in ('x','y','z','t')))
                    if i:self.assertGreater(q.t,p.points[i-1].t)
                self.assertAlmostEqual(p.duration,p.points[p.count-1].t)
                for name in ('rim_at','score_at','out_at'):
                    event=getattr(p,name)
                    self.assertTrue(event==-1 or 0<=event<=p.duration)
                self.assertEqual(p.rim,p.rim_at>=0)
                self.assertEqual(p.made,p.score_at>=0)
                if basketball:
                    expected=-1
                    for q in p.points[:p.count]:
                        if q.y<=6.25:expected=-1
                        elif expected<0 and q.z-.12>4.3:expected=q.t
                    self.assertAlmostEqual(p.out_at,-1 if p.made else expected)
                else:
                    outside=[q for q in p.points[:p.count] if abs(q.x)>.78 or q.y<0 or q.y>3]
                    self.assertEqual(bool(outside),p.out_at>=0)
                    if outside:self.assertAlmostEqual(p.out_at,outside[0].t)
                if p.cup>=0:self.assertTrue(args[-1]&(1<<p.cup))
                rim|=p.rim;bounce|=p.bounced
        self.assertTrue(rim);self.assertTrue(bounce)

    def test_sample_interpolates_and_clamps(self):
        p=simulate(True)
        for t in (-1,0,.1,.7,20):
            q=lib.toss_sample(C.byref(p),t)
            self.assertTrue(math.isfinite(q.x+q.y+q.z))
        self.assertEqual(bytes(lib.toss_sample(C.byref(p),20)),bytes(p.points[p.count-1]))

    def test_app_game_flow_and_controls(self):
        self.assertEqual(lib.test_toss_flow(),0)

    def test_animation_matches_full_redraw(self):
        self.assertEqual(lib.test_toss_animation_matches_full_frame(),0)

    def test_incremental_animation_preserves_scenery_and_matches_full_frames(self):
        self.assertEqual(lib.test_toss_incremental_frames(),0)

    def test_extreme_shots_render_within_display(self):
        self.assertEqual(lib.test_toss_render_sweep(),0)

if __name__=='__main__':unittest.main()
