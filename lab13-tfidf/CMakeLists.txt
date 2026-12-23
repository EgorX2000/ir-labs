cmake_minimum_required(VERSION 3.20)
project(mai_lab13_tfidf LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(LAB11_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../lab11-compression")
add_subdirectory("../shared" shared_cpp)

# Lab 11 owns the v2 format, the codecs and the compressed reader. Lab 13 only
# consumes compressed containers; it does not build or read the raw format in
# production code.
add_library(lab11_index STATIC
  "${LAB11_DIR}/src/index_v2.cpp"
  "${LAB11_DIR}/src/codec.cpp"
  "${LAB11_DIR}/src/dictionary_codec.cpp"
  "${LAB11_DIR}/src/compressed_index.cpp"
  "${LAB11_DIR}/src/index_compress.cpp")
target_include_directories(lab11_index PUBLIC "${LAB11_DIR}/include")
target_link_libraries(lab11_index PUBLIC mai_tokenizer)
target_compile_options(lab11_index PRIVATE -Wall -Wextra -Wpedantic)

add_library(lab13_core STATIC
  src/tfidf.cpp
  src/query.cpp
  src/ranked_search.cpp)
target_include_directories(lab13_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(lab13_core PUBLIC lab11_index)
target_compile_options(lab13_core PRIVATE -Wall -Wextra -Wpedantic)

add_executable(lab13-search src/search_main.cpp)
target_link_libraries(lab13-search PRIVATE lab13_core)
target_compile_options(lab13-search PRIVATE -Wall -Wextra -Wpedantic)

add_subdirectory("../shared/.deps/googletest-1.17.0" googletest EXCLUDE_FROM_ALL)

add_executable(ranking-tests tests/ranking_tests.cpp)
target_link_libraries(ranking-tests PRIVATE lab13_core GTest::gtest_main)
target_compile_options(ranking-tests PRIVATE -Wall -Wextra -Wpedantic)

include(CTest)
if(BUILD_TESTING)
  include(GoogleTest)
  gtest_discover_tests(ranking-tests)
endif()
