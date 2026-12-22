# SPARKADE -- nineteen arcade games in the look of sparkade.de, for the PicoBoy Color Plus
#
#   ./build.sh        builds dist/sparkade.uf2
cmake_minimum_required(VERSION 3.13)

set(PICO_PLATFORM rp2350-arm-s)
set(PICO_BOARD    pico2)

include(pico_sdk_import.cmake)
project(sparkade C CXX ASM)
set(CMAKE_C_STANDARD 11)
pico_sdk_init()

file(GLOB GAMES ${CMAKE_CURRENT_LIST_DIR}/src/games/*.c)
add_executable(sparkade
    src/sp_core.c
    src/sp_gfx.c
    src/sp_snd.c
    ${GAMES}
    src/pbc/main.c
    src/pbc/display.c
    src/pbc/input.c
    src/pbc/audio.c
)
target_include_directories(sparkade PRIVATE src)
target_compile_definitions(sparkade PRIVATE
    PICO_FLASH_SIZE_BYTES=16777216      # the pico2 board file says 4 MB
    PICO_STACK_SIZE=0x1000              # the stack bank is 4 KB: no big arrays as local variables
    PICO_USE_STACK_GUARDS=1
)
target_compile_options(sparkade PRIVATE -Wall -Wextra -Wno-unused-parameter -Wdouble-promotion
    -O2 -fno-strict-aliasing -fsingle-precision-constant)
# the drawing is where the time goes
set_source_files_properties(src/sp_gfx.c PROPERTIES COMPILE_FLAGS "-O3")
target_link_libraries(sparkade
    pico_stdlib hardware_spi hardware_dma hardware_pwm hardware_gpio hardware_clocks hardware_flash hardware_sync
)
# no serial console: UART0's default pins are the joystick's CENTER and RIGHT
pico_enable_stdio_uart(sparkade 0)
# USB only as a way in for a new firmware: a serial port that sends the board to
# BOOTSEL when it is opened at 1200 baud (PBC+ Autoflash does that), and picotool's
# reset interface. Nothing is printed.
pico_enable_stdio_usb(sparkade 1)
target_compile_definitions(sparkade PRIVATE
    PICO_STDIO_USB_ENABLE_RESET_VIA_BAUD_RATE=1
    PICO_STDIO_USB_ENABLE_RESET_VIA_VENDOR_INTERFACE=1
    PICO_STDIO_USB_CONNECT_WAIT_TIMEOUT_MS=0
    USBD_PRODUCT="PBC+ SPARKADE"
)
# panic and failed assertions end on the panel (src/pbc/main.c)
target_link_options(sparkade PRIVATE -Wl,--wrap=panic -Wl,--wrap=hard_assertion_failure)
pico_add_extra_outputs(sparkade)
