set(SPORTS_MODEL_SOURCES
    src/games/toss.c
    src/games/bowling/classifier.c
    src/games/bowling/physics.c
    src/games/bowling/scoring.c)
set(SPORTS_APP_SOURCES
    src/games/session.c
    src/app/state.c
    src/app/commands.c
    src/app/input.c
    src/app/render.c
    src/ui/menu.c
    src/ui/settings.c
    src/games/bowling/session.c
    src/games/bowling/collection.c)
set(SPORTS_PREVIEW_SOURCES
    src/ui/draw.c
    src/ui/animation_memory.c
    src/ui/sprite.c
    src/ui/players.c
    src/ui/game_hud.c
    src/games/basketball/view.c
    src/games/cup_pong/view.c)
set(SPORTS_VIEW_SOURCES ${SPORTS_PREVIEW_SOURCES} src/games/bowling/view.c src/games/bowling/animation.c)
set(SPORTS_IMU_SOURCES src/drivers/imu/imu.c src/drivers/imu/mpu6050.c)
set(SPORTS_VGA_SOURCE src/drivers/vga/vga16_graphics_v3.c)
foreach(list_name SPORTS_MODEL_SOURCES SPORTS_APP_SOURCES SPORTS_PREVIEW_SOURCES
        SPORTS_VIEW_SOURCES SPORTS_IMU_SOURCES SPORTS_VGA_SOURCE)
    list(TRANSFORM ${list_name} PREPEND "${PROJECT_SOURCE_DIR}/")
endforeach()
