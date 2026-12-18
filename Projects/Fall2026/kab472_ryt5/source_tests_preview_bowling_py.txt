"""Build native bowling adapter, test navigation/physics and render the VGA UI.

Run python3 tests/preview_bowling.py; requires cc and Pillow, no training CSV.
"""
import ctypes as C
import os
from pathlib import Path
import subprocess
import sys
import unittest

from PIL import Image, ImageDraw

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / 'build/bowling_ui'
WIDE = OUT / 'monitor_16x9'
SCENES = [
    ('49_player_setup', 7, 1, 5, 0),
    ('50_multiplayer_results', 8, 1, 0, 0),
    ('51_multiplayer_bowling', 1, 1, 15, 0),
    ('52_multiplayer_basketball', 3, 1, 15, 0),
    ('53_multiplayer_cup_pong', 4, 1, 15, 0),
    ('54_two_player_bowling', 1, 1, 16, 0),
    ('55_two_player_basketball', 3, 1, 16, 0),
    ('56_two_player_cup_pong', 4, 1, 16, 0),
    ('57_multiplayer_ball_in_play', 4, 5, 16, .3),
    ('01_game_menu', 0, 1, 0, 0),
    ('02_calibrate', 1, 0, 0, 0),
    ('03_ready', 1, 1, 0, 0),
    ('04_countdown', 1, 3, 0, 0),
    ('05_throw_now', 1, 4, 1, 0),
    ('06_ball_start', 1, 5, 0, 0),
    ('07_ball_rolling', 1, 5, 0, .7),
    ('08_result', 1, 5, 0, 20),
    ('09_settings', 2, 1, 0, 0),
    ('10_basketball_ready', 3, 1, 0, 0),
    ('11_cup_pong_ready', 4, 1, 0, 0),
    ('12_quit', 5, 1, 0, 0),
    ('13_sensor_error', 1, 7, 0, 0),
    ('14_bad_capture', 1, 6, 0, 0),
    ('15_calibrating', 1, 2, 0, 0),
    ('19_tuning_ready', 6, 1, 0, 0),
    ('20_tuning_result', 6, 5, 0, 20),
    ('21_tuning_countdown', 6, 3, 0, 0),
    ('22_tuning_throw_now', 6, 4, 1, 0),
    ('23_collection_prompt', 6, 1, 3, 0),
    ('24_collection_review', 6, 5, 4, 20),
    ('25_collection_saving', 6, 5, 5, 20),
    ('26_collection_aim', 6, 5, 6, 20),
    ('27_collection_settings', 6, 5, 7, 20),
    ('28_collection_skip', 6, 5, 8, 20),
    ('29_tuning_sensor_error', 6, 7, 0, 0),
    ('30_tuning_offline', 6, 0, 20, 0),
    ('31_tuning_needs_cal', 6, 0, 0, 0),
    ('32_basketball_calibrate', 3, 0, 0, 0),
    ('33_basketball_countdown', 3, 3, 0, 0),
    ('34_basketball_throw_now', 3, 4, 1, 0),
    ('35_basketball_flying', 3, 5, 0, .5),
    ('36_basketball_basket', 3, 5, 0, 20),
    ('37_basketball_miss', 3, 5, 9, 20),
    ('38_basketball_complete', 3, 5, 10, 20),
    ('39_cup_pong_flying', 4, 5, 0, .3),
    ('40_cup_pong_scored', 4, 5, 0, 20),
    ('41_cup_pong_miss', 4, 5, 9, 20),
    ('42_cup_pong_cleared', 4, 5, 10, 20),
    ('43_cup_pong_out_of_throws', 4, 5, 11, 20),
    ('44_cup_pong_sensor_error', 4, 7, 0, 0),
    ('45_basketball_offline', 3, 0, 20, 0),
    ('46_bowling_pins_settling', 1, 5, 0, 4.0),
]


def main():
    OUT.mkdir(parents=True, exist_ok=True)
    WIDE.mkdir(exist_ok=True)
    # Keep the existing test adapter's expected path; ctypes loads native binaries
    # by content, so the .dll suffix also works on macOS/Linux.
    library = ROOT / 'build/bowling_native.dll'
    from native_build import build_game
    build_game(library)
    lib = C.CDLL(str(library))
    result = lib.test_navigation()
    if result:
        raise AssertionError(f'Navigation check failed: {result}')
    # Exercise the same C model and animation data used by the firmware.
    sys.path.insert(0, str(ROOT / 'tests'))
    from test_bowling_native import BowlingTests
    suite = unittest.TestSuite(BowlingTests(name) for name in (
        'test_joystick_position_and_capture_lock',
        'test_straight_and_first_pin', 'test_hook_sign_and_symmetry',
        'test_pin_chain_and_settling', 'test_collision_sweep_bounds_and_determinism',
        'test_speed_gain_and_gutter', 'test_randomness_and_tuning_bounds',
        'test_stationary_rejected', 'test_game_known_scores',
        'test_game_pending_bonuses_and_standing_pins','test_tenth_frame_bonus_racks',
        'test_sparse_rack_physics','test_random_complete_games','test_match_command_flow'))
    if not unittest.TextTestRunner(verbosity=2).run(suite).wasSuccessful():
        raise AssertionError('Bowling physics regression')
    lib.test_ui.argtypes = [C.c_int, C.c_int, C.c_uint, C.c_float]
    lib.test_ui.restype = C.POINTER(C.c_ubyte)
    palette = [channel for i in range(16) for channel in
               (255 if i & 8 else 0, (i & 3) * 85, 255 if i & 4 else 0)]
    lib.test_match_ui.argtypes=[C.c_int]
    lib.test_match_ui.restype=C.POINTER(C.c_ubyte)
    match_scenes=['16_second_roll','17_tenth_bonus','18_game_over','47_seven_ten_split','48_two_roll_frame']
    all_scenes=SCENES+[(name,-1,i,0,0) for i,name in enumerate(match_scenes)]
    height=((len(all_scenes)+2)//3)*504
    sheet = Image.new('RGB', (1920, height), '#151c22')
    draw = ImageDraw.Draw(sheet)
    for index, (name, view, state, selection, seconds) in enumerate(all_scenes):
        pixels = lib.test_match_ui(state) if view<0 else lib.test_ui(view, state, selection, seconds)
        if lib.test_bounds_errors():
            raise AssertionError(f'Out-of-bounds drawing: {name}')
        frame = Image.frombytes('P', (640, 480), C.string_at(pixels, 640 * 480))
        frame.putpalette(palette)
        frame = frame.convert('RGB')
        frame.save(OUT / (name + '.png'))
        # The Dell monitor's Fill/16:9 mode stretches the 640x480 signal to
        # square-looking 16:9 output. Nearest-neighbor preserves VGA pixels.
        frame.resize((854, 480), Image.Resampling.NEAREST).save(WIDE / (name + '.png'))
        x, y = index % 3 * 640, index // 3 * 504
        draw.text((x + 12, y + 6), name.replace('_', ' '), fill='white')
        sheet.paste(frame, (x, y + 24))
    sheet.save(OUT / 'all_states.png')
    wide_sheet = sheet.resize((2562, height), Image.Resampling.NEAREST)
    wide_sheet.save(WIDE / 'all_states.png')
    print(f'Navigation passed; rendered {len(all_scenes)} states within 640x480.')
    print(OUT / 'all_states.png')
    print(WIDE / 'all_states.png')


if __name__ == '__main__':
    main()
