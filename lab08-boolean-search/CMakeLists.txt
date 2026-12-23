cmake_minimum_required(VERSION 3.20)
project(boolean_search LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 17)

add_subdirectory("../shared" shared_cpp)

add_executable(boolean-search search.cpp main.cpp)
target_link_libraries(boolean-search PRIVATE mai_tokenizer)
target_include_directories(boolean-search PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})

add_subdirectory("../shared/.deps/googletest-1.17.0" googletest EXCLUDE_FROM_ALL)

add_executable(search-tests search_tests.cpp search.cpp)
target_link_libraries(search-tests PRIVATE GTest::gtest_main mai_tokenizer)
target_include_directories(search-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})

include(CTest)
if(BUILD_TESTING)
  include(GoogleTest)
  gtest_discover_tests(search-tests)
endif()