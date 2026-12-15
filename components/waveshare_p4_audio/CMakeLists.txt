idf_component_register(SRCS "waveshare_p4_audio.c" INCLUDE_DIRS "include"
    PRIV_REQUIRES esp_driver_i2c esp_driver_i2s)
if("$ENV{LAKESHARK_XASH_TDISPLAY}" STREQUAL "ON")
    target_compile_definitions(${COMPONENT_LIB} PRIVATE LAKESHARK_XASH_TDISPLAY=1)
endif()
