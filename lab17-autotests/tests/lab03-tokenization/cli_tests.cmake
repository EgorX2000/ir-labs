cmake_minimum_required(VERSION 3.30)
include("${CMAKE_CURRENT_LIST_DIR}/../shared/cli_tests.cmake")
set(empty "${WORK_DIR}/empty.txt")

if(SCENARIO STREQUAL "JsonLines")
    set(input "${WORK_DIR}/texts.jsonl")
    file(WRITE "${input}" [=[{"text":""}
{"text":" \n\t…!?"}
{"text":"Тест, тест!"}
{"text":"и в на"}
{"text":"ЁЖ ёж ЕЖ"}
{"text":"е\u0308ж"}
{"text":"cafe\u0301 CAFÉ"}
{"text":"RTX 4090 DDR5 3DNews"}
{"text":"Core i7-13700K"}
{"text":"Wi-Fi USB‑C 64‐битный"}
{"text":"один—два три–четыре"}
{"text":"3,5 3.5 12,3ГГц"}
{"text":"don't l’été"}
{"text":"до__после"}
{"text":"-слово слово- x--y"}
{"text":"😀 Обзор ✔"}
{"text":"C++ C#"}
{"text":"1920×1080"}
{"text":"192.168.0.1"}
{"text":"USB 3.2/3.0"}
{"text":"test@example.com"}
{"text":"https://site.ru/a-b"}
{"text":"последнее"}
{"text":"−3.5 +10%"}]=])
    check_cli(0 "" "${input}" --stdin)
    check_json_lines("${cli_stdout}" [=[
        [{"tokens":[]}, {"tokens":[]}, {"tokens":["тест","тест"]},
         {"tokens":["и","в","на"]}, {"tokens":["еж","еж","еж"]}, {"tokens":["еж"]},
         {"tokens":["café","café"]}, {"tokens":["rtx","4090","ddr5","3dnews"]},
         {"tokens":["core","i7-13700k"]}, {"tokens":["wi-fi","usb-c","64-битный"]},
         {"tokens":["один","два","три","четыре"]}, {"tokens":["3.5","3.5","12.3","ггц"]},
         {"tokens":["don't","l'été"]}, {"tokens":["до","после"]},
         {"tokens":["слово","слово","x","y"]}, {"tokens":["обзор"]},
         {"tokens":["c","c"]}, {"tokens":["1920","1080"]}, {"tokens":["192.168","0.1"]},
         {"tokens":["usb","3.2","3.0"]}, {"tokens":["test","example","com"]},
         {"tokens":["https","site","ru","a-b"]}, {"tokens":["последнее"]},
         {"tokens":["3.5","10"]}]
    ]=])
elseif(SCENARIO STREQUAL "InvalidInput")
    check_cli(0 "--stdin" "${empty}" --help)
    check_cli(1 "invalid numeric value" "${empty}" --limit -1)
    check_cli(1 "invalid numeric value" "${empty}" --limit 9223372036854775808)
    file(WRITE "${WORK_DIR}/invalid.jsonl" "{\"text\":3}\n")
    check_cli(1 "Invalid test text" "${WORK_DIR}/invalid.jsonl" --stdin)

    set(config "${WORK_DIR}/invalid.yaml")
    set(output "${WORK_DIR}/invalid-result.json")
    file(REMOVE "${config}" "${output}")
    check_cli(1 "Cannot open YAML" "${empty}" --config "${config}" --output "${output}")
    file(WRITE "${config}" "db: [\n")
    check_cli(1 "Invalid YAML" "${empty}" --config "${config}" --output "${output}")
    file(WRITE "${config}" "db: {}\n")
    check_cli(1 "db.uri" "${empty}" --config "${config}" --output "${output}")
    file(WRITE "${config}" "db: {uri: invalid, name: test}\n")
    check_cli(1 "Invalid MongoDB URI" "${empty}" --config "${config}" --output "${output}")
    if(EXISTS "${output}")
        message(FATAL_ERROR "Invalid configuration produced a result file")
    endif()
elseif(SCENARIO STREQUAL "MongoDB")
    set(output "${WORK_DIR}/tokenization.json")
    file(REMOVE "${output}")
    check_cli(0 "" "${empty}" --config "${MONGO_CONFIG}" --limit 32 --output "${output}")
    file(READ "${output}" sample)
    check_sample("${sample}")
    string(JSON status GET "${sample}" read filter status)
    if(NOT status STREQUAL "accepted")
        message(FATAL_ERROR "Unexpected MongoDB status filter: ${status}")
    endif()
endif()
