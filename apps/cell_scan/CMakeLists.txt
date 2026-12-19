# cell_scan: finds the LTE cells around the board. Receive only: no transmit code is linked (checked after the link,
# no_tx.cmake), it needs no SIM, no lab and nothing from private/.
cmake_minimum_required(VERSION 3.22)

# Everything is vendored: no component manager, no network at configure time.
set(ENV{IDF_COMPONENT_MANAGER} 0)
set(EXTRA_COMPONENT_DIRS "${CMAKE_CURRENT_LIST_DIR}/../../components")
set(SDKCONFIG_DEFAULTS "${CMAKE_CURRENT_LIST_DIR}/../../components/lte_netif/sdkconfig.lte"
                       "${CMAKE_CURRENT_LIST_DIR}/sdkconfig.defaults")
# CELL_SCAN_BOARD=<name> in the environment adds sdkconfig.board.<name> (a new sdkconfig only: an existing one keeps
# its board; menuconfig "cell_scan" > "Board" changes it).
if(DEFINED ENV{CELL_SCAN_BOARD})
  set(board_defaults "${CMAKE_CURRENT_LIST_DIR}/sdkconfig.board.$ENV{CELL_SCAN_BOARD}")
  if(NOT EXISTS "${board_defaults}")
    message(FATAL_ERROR "CELL_SCAN_BOARD: no ${board_defaults}")
  endif()
  list(APPEND SDKCONFIG_DEFAULTS "${board_defaults}")
endif()

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
# Only main and what it REQUIRES (plus IDF's common components).
idf_build_set_property(MINIMAL_BUILD ON)
# No home paths in the image or its debug info (the release workflow publishes it).
get_filename_component(repo "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
foreach(map "$ENV{HOME}=~" "$ENV{IDF_PATH}=/IDF" "${repo}=.") # the last match wins
  if(NOT map MATCHES "^=")
    idf_build_set_property(COMPILE_OPTIONS "-ffile-prefix-map=${map}" APPEND)
  endif()
endforeach()
project(cell_scan)

add_custom_command(TARGET ${CMAKE_PROJECT_NAME}.elf POST_BUILD
  COMMAND ${CMAKE_COMMAND} -DNM=${CMAKE_NM} -DELF=$<TARGET_FILE:${CMAKE_PROJECT_NAME}.elf>
          -P ${CMAKE_CURRENT_LIST_DIR}/no_tx.cmake)
