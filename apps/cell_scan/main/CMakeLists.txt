set(repo ${CMAKE_CURRENT_LIST_DIR}/../../..)

# The console (app_main.c, on apps/lab_shell.c), the scan (scan.c) and the cell search (pss.c, sss.c, synth.c and
# sib1.c: plain C, also built on the PC).
# The XIAO ESP32-S3 only: the temperature sensor and the crystal's temperature curve (xtal_temp.c). The source is
# built only for that board; its two components are required always (requirements are resolved before sdkconfig is
# read), and nothing from them is linked unless xtal_temp.c calls it.
set(board_srcs "")
if(CONFIG_CELL_SCAN_BOARD_XIAO_ESP32S3)
  set(board_srcs "xtal_temp.c")
endif()
idf_component_register(SRCS "app_main.c" "scan.c" "pss.c" "sss.c" "synth.c" "sib1.c" "../../lab_shell.c" ${board_srcs}
                       INCLUDE_DIRS "." "../.."
                       REQUIRES esp_sdr sdr_os lte_phy board_xtal esp_timer esp_driver_tsens nvs_flash)
# lte_phy_internal.h (the PHY worker's start) is not in lte_phy's public include folder.
target_include_directories(${COMPONENT_LIB} PRIVATE ${repo}/components/lte_phy)
set_source_files_properties(pss.c sss.c synth.c PROPERTIES COMPILE_OPTIONS "-O2;-ffast-math")

# The build stamp (apps/build_stamp.cmake): <build dir>/build_stamp/build_stamp.h, given to app_main.c.
set(stamp_h ${CMAKE_BINARY_DIR}/build_stamp/build_stamp.h)
add_custom_target(lte_build_stamp
  COMMAND ${CMAKE_COMMAND} -DSRC_DIR=${repo} -DOUT=${stamp_h}
          -P ${repo}/apps/build_stamp.cmake
  BYPRODUCTS ${stamp_h}
  COMMENT "Refreshing the build stamp")
add_dependencies(${COMPONENT_LIB} lte_build_stamp)
set_source_files_properties(app_main.c PROPERTIES COMPILE_OPTIONS "-include;${stamp_h}"
                                                  OBJECT_DEPENDS ${stamp_h})
