add_executable(teapot)

pico_generate_pio_header(teapot ${CMAKE_CURRENT_LIST_DIR}/ntsc.pio)
pico_generate_pio_header(teapot ${CMAKE_CURRENT_LIST_DIR}/pal.pio)

# Enable this for PAL
if (1)
    target_compile_definitions(teapot PRIVATE
        PAL=1
        PLL_SYS_REFDIV=2
        PLL_SYS_VCO_FREQ_HZ=1206000000
        PLL_SYS_POSTDIV1=4
        PLL_SYS_POSTDIV2=2
        SYS_CLK_HZ=150750000
    )
endif()

target_sources(teapot PRIVATE teapot.c teapot_demo.c hfill_nybble_pattern.S teapot_demo.h teapot_data.h simple_bold_font_8x8_le1bit.h)

# pull in common dependencies
target_link_libraries(teapot pico_stdlib pico_multicore hardware_pio hardware_dma)

# create map/bin/hex file etc.
pico_add_extra_outputs(teapot)

