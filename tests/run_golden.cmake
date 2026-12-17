execute_process(COMMAND ${CLI} ${IN} --depth 5
                OUTPUT_VARIABLE out RESULT_VARIABLE rc)
if(NOT rc EQUAL 0)
  message(FATAL_ERROR "ob_cli exited with ${rc}")
endif()
file(READ ${EXPECTED} exp)
if(NOT out STREQUAL exp)
  message(FATAL_ERROR "Output differs from ${EXPECTED}:\nGot:\n${out}\nExpected:\n${exp}")
endif()
