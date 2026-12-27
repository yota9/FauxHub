cmake_minimum_required(VERSION 3.16)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
set(PROJECT_VER "1.9")                  # shown on the station's web page
project(fauxhub)

# One file for both USB (address 0x0) and the station's web page
idf_build_get_property(python PYTHON)
add_custom_target(firmware ALL
    COMMAND ${python} -m esptool --chip ${IDF_TARGET} merge_bin -o fauxhub-firmware.bin @flash_args
    WORKING_DIRECTORY ${CMAKE_BINARY_DIR}
    DEPENDS gen_project_binary bootloader partition_table_bin blank_ota_data
    VERBATIM)
