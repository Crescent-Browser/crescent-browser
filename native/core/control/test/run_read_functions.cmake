# Runs the page functions against a stub of a page with Node: the dumper writes them, the script runs them.
execute_process(COMMAND ${DUMP} OUTPUT_FILE ${OUT} RESULT_VARIABLE dumped)
if(NOT dumped EQUAL 0)
  message(FATAL_ERROR "could not write the page functions")
endif()
execute_process(COMMAND ${NODE} ${TEST} ${OUT} RESULT_VARIABLE ran)
if(NOT ran EQUAL 0)
  message(FATAL_ERROR "the page functions failed their checks")
endif()
