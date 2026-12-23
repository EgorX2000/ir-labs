function(add_cli_test target scenario)
    set(work_dir "${CMAKE_CURRENT_BINARY_DIR}/cli-tests/${scenario}")
    add_test(NAME "${target}.CLI.${scenario}"
        COMMAND "${CMAKE_COMMAND}"
            "-DEXE=$<TARGET_FILE:${target}>"
            "-DWORK_DIR=${work_dir}"
            "-DSCENARIO=${scenario}"
            "-DMONGO_CONFIG=${MAI_TEST_MONGODB_CONFIG}"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/cli_tests.cmake")
    set_tests_properties("${target}.CLI.${scenario}" PROPERTIES TIMEOUT 45)
endfunction()

function(check_cli expected_exit expected_message input)
    execute_process(COMMAND "${EXE}" ${ARGN} INPUT_FILE "${input}"
        WORKING_DIRECTORY "${WORK_DIR}" ENCODING UTF-8 TIMEOUT 15
        RESULT_VARIABLE status OUTPUT_VARIABLE stdout ERROR_VARIABLE stderr)
    if(NOT status STREQUAL "${expected_exit}")
        message(FATAL_ERROR "${ARGN}: expected exit ${expected_exit}, got ${status}\n${stderr}")
    endif()
    if(expected_exit EQUAL 0)
        set(message_text "${stdout}")
    else()
        if(NOT stdout STREQUAL "")
            message(FATAL_ERROR "${ARGN}: failed command wrote to stdout: ${stdout}")
        endif()
        set(message_text "${stderr}")
    endif()
    string(FIND "${message_text}" "${expected_message}" position)
    if(position EQUAL -1)
        message(FATAL_ERROR "${ARGN}: expected '${expected_message}' in: ${message_text}")
    endif()
    set(cli_stdout "${stdout}" PARENT_SCOPE)
endfunction()

function(check_json_lines actual expected)
    string(STRIP "${actual}" actual)
    string(REPLACE "\r\n" "\n" actual "${actual}")
    string(REPLACE "\n" "," actual "${actual}")
    string(JSON matches EQUAL "[${actual}]" "${expected}")
    if(NOT matches)
        message(FATAL_ERROR "Unexpected JSONL:\n[${actual}]\nExpected:\n${expected}")
    endif()
endfunction()

function(check_sample json)
    string(JSON documents GET "${json}" ${ARGN} documents)
    string(JSON tokens GET "${json}" ${ARGN} tokens)
    string(JSON hash GET "${json}" ${ARGN} corpus_sha256)
    string(LENGTH "${hash}" hash_length)
    if(documents LESS 1 OR documents GREATER 32 OR tokens LESS 1
            OR NOT hash_length EQUAL 64 OR NOT hash MATCHES "^[0-9a-f]+$")
        message(FATAL_ERROR "Invalid statistics for a sample of 32 accepted articles")
    endif()
endfunction()

if(CMAKE_SCRIPT_MODE_FILE)
    file(MAKE_DIRECTORY "${WORK_DIR}")
    file(WRITE "${WORK_DIR}/empty.txt" "")
else()
    set(MAI_TEST_MONGODB_CONFIG "" CACHE FILEPATH "YAML config for optional read-only CLI tests")
endif()
