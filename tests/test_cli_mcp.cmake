execute_process(
    COMMAND "${CMAKE_COMMAND}" -E env LC_ALL=zh_CN.UTF-8 LC_MESSAGES=en_US.UTF-8
        "${DS_CLI}" --help
    RESULT_VARIABLE status OUTPUT_VARIABLE help_zh TIMEOUT 3)
if(NOT status EQUAL 0 OR NOT help_zh MATCHES "只读 Linux" OR NOT help_zh MATCHES "AI 使用流程")
    message(FATAL_ERROR "Chinese help selection failed")
endif()

execute_process(
    COMMAND "${CMAKE_COMMAND}" -E env LC_ALL=zh_CN.UTF-8 "${DS_CLI}" -h --lang en
    RESULT_VARIABLE status OUTPUT_VARIABLE help_en TIMEOUT 3)
if(NOT status EQUAL 0 OR NOT help_en MATCHES "read-only Linux" OR NOT help_en MATCHES "Agent workflow")
    message(FATAL_ERROR "Explicit English help selection failed")
endif()

execute_process(
    COMMAND "${DS_CLI}" --lang zh --help-ai
    RESULT_VARIABLE status OUTPUT_VARIABLE ai_help TIMEOUT 3)
if(NOT status EQUAL 0 OR NOT ai_help MATCHES "disksonde_probe" OR ai_help MATCHES "选项")
    message(FATAL_ERROR "Focused AI help failed")
endif()

set(input "${DS_TEST_DIR}/disksonde-mcp-test-input.jsonl")
file(WRITE "${input}" [=[{"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-11-25","capabilities":{},"clientInfo":{"name":"disksonde-test","version":"1"}}}
{"jsonrpc":"2.0","method":"notifications/initialized"}
{"jsonrpc":"2.0","id":"tools","method":"tools/list"}
{"jsonrpc":"2.0","id":"probe","method":"tools/call","params":{"name":"disksonde_probe","arguments":{"path":"/","kernel_log":"/dev/null","deadline_ms":3000}}}
{"jsonrpc":"2.0","id":"invalid","method":"tools/call","params":{"name":"disksonde_probe","arguments":{"deadline_ms":99}}}
]=])
execute_process(
    COMMAND "${DS_CLI}" --mcp
    INPUT_FILE "${input}" RESULT_VARIABLE status OUTPUT_VARIABLE messages ERROR_VARIABLE errors
    TIMEOUT 5)
file(REMOVE "${input}")

if(NOT status EQUAL 0 OR NOT errors STREQUAL "")
    message(FATAL_ERROR "MCP process failed: ${status}: ${errors}")
endif()
string(REGEX MATCHALL [=["jsonrpc" *: *"2\.0"]=] frames "${messages}")
list(LENGTH frames frame_count)
if(NOT frame_count EQUAL 4)
    message(FATAL_ERROR "Expected four responses: ${messages}")
endif()
if(NOT messages MATCHES [=["protocolVersion" *: *"2025-11-25"]=] OR
   NOT messages MATCHES [=["name" *: *"disksonde_probe"]=] OR
   NOT messages MATCHES [=["readOnlyHint" *: *true]=] OR
   NOT messages MATCHES [=["structuredContent" *: *\{ *"schema_version" *: *2]=] OR
   NOT messages MATCHES [=["isError" *: *true]=])
    message(FATAL_ERROR "Unexpected MCP responses: ${messages}")
endif()

function(check_lane_status fixture expected)
    set(path "${DS_TEST_DIR}/disksonde-lane-status.json")
    file(WRITE "${path}" "${fixture}")
    execute_process(COMMAND "${DS_CLI}" --lane-off-duty
        INPUT_FILE "${path}" RESULT_VARIABLE status TIMEOUT 2)
    file(REMOVE "${path}")
    if(NOT status EQUAL expected)
        message(FATAL_ERROR "Unexpected LaneApp duty decision: ${status} for ${fixture}")
    endif()
endfunction()

check_lane_status([=[{"code":0,"data":{"loginStatus":"0"}}]=] 0)
check_lane_status([=[{"code":0,"data":{"loginStatus":"1"}}]=] 1)
check_lane_status([=[{"code":0,"data":{"loginStatus":0}}]=] 1)
check_lane_status([=[{"code":0,"data":{"loginStatus":"1","loginStatus":"0"}}]=] 1)
check_lane_status([=[{"code":1,"data":{"loginStatus":"0"}}]=] 1)
check_lane_status([=[{"data":{"loginStatus":"0"}}]=] 1)
