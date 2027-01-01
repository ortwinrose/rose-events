# Runs PROGRAM and compares what it prints with EXPECTED, the output the documentation shows
execute_process(COMMAND ${PROGRAM} RESULT_VARIABLE result OUTPUT_VARIABLE output)
if(NOT result EQUAL 0)
   message(FATAL_ERROR "${PROGRAM} failed: ${result}")
endif()
file(READ ${EXPECTED} expected)
# Lines that mark the sections the documentation shows
string(REGEX REPLACE "[^\n]*--8<-- \\[[^\n]*\n" "" expected "${expected}")
string(REPLACE "\r" "" output "${output}")
string(REPLACE "\r" "" expected "${expected}")
if(NOT output STREQUAL expected)
   message(FATAL_ERROR "${PROGRAM} printed\n${output}\ninstead of\n${expected}")
endif()
