# Additional clean files
cmake_minimum_required(VERSION 3.16)

if("${CONFIG}" STREQUAL "" OR "${CONFIG}" STREQUAL "Debug")
  file(REMOVE_RECURSE
  "CMakeFiles\\OAAY_Help_autogen.dir\\AutogenUsed.txt"
  "CMakeFiles\\OAAY_Help_autogen.dir\\ParseCache.txt"
  "OAAY_Help_autogen"
  )
endif()
