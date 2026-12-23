cmake_minimum_required(VERSION 3.30)
project(mai_lab11_compression LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(SHARED_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../shared")

# Lab 11 owns the version 2 index: it builds the uncompressed index from the
# corpus and writes the compressed containers. Lab 13 reads those containers.
set(MAI_TOKENIZER_ONLY OFF CACHE BOOL "" FORCE)
add_subdirectory("${SHARED_DIR}" shared_cpp)

add_library(lab11_core STATIC
  src/index_v2.cpp
  src/codec.cpp
  src/dictionary_codec.cpp
  src/compressed_index.cpp
  src/index_compress.cpp)
target_include_directories(lab11_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(lab11_core PUBLIC mai_tokenizer)
target_compile_options(lab11_core PRIVATE -Wall -Wextra -Wpedantic)

# Build the raw v2 index from MongoDB.
add_executable(lab11-build src/build_main.cpp)
target_link_libraries(lab11-build PRIVATE lab11_core mai_corpus)
target_compile_options(lab11-build PRIVATE -Wall -Wextra -Wpedantic)

# Compress a raw v2 index with a selected codec.
add_executable(lab11-compress src/compress_main.cpp)
target_link_libraries(lab11-compress PRIVATE lab11_core)
target_compile_options(lab11-compress PRIVATE -Wall -Wextra -Wpedantic)

add_executable(lab11-index-info src/index_info_main.cpp)
target_link_libraries(lab11-index-info PRIVATE lab11_core)
target_compile_options(lab11-index-info PRIVATE -Wall -Wextra -Wpedantic)

add_executable(lab11-verify src/verify_main.cpp)
target_link_libraries(lab11-verify PRIVATE lab11_core)
target_compile_options(lab11-verify PRIVATE -Wall -Wextra -Wpedantic)

add_executable(lab11-measure src/measure_main.cpp)
target_link_libraries(lab11-measure PRIVATE lab11_core)
target_compile_options(lab11-measure PRIVATE -Wall -Wextra -Wpedantic)

add_subdirectory("${SHARED_DIR}/.deps/googletest-1.17.0" googletest EXCLUDE_FROM_ALL)

add_executable(codec-tests tests/codec_tests.cpp)
target_link_libraries(codec-tests PRIVATE lab11_core GTest::gtest_main)
target_compile_options(codec-tests PRIVATE -Wall -Wextra -Wpedantic)

add_executable(index-tests tests/index_tests.cpp)
target_link_libraries(index-tests PRIVATE lab11_core GTest::gtest_main)
target_compile_options(index-tests PRIVATE -Wall -Wextra -Wpedantic)

include(CTest)
if(BUILD_TESTING)
  include(GoogleTest)
  gtest_discover_tests(codec-tests DISCOVERY_TIMEOUT 30)
  gtest_discover_tests(index-tests DISCOVERY_TIMEOUT 30)
endif()
