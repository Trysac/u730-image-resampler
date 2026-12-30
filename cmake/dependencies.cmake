# Factory-owned file: agents must not edit it. One block per dependency of vcpkg.json, written by
# scripts/add_dependency.cmake from the port's own usage notes: its find_package call and the targets the library
# (FABRICA_LIBRARY_TARGETS) or the tests (FABRICA_TEST_TARGETS) link. Test ports are found only in this repository's own
# build: a project that adds this library as a subdirectory does not need them.
set(FABRICA_LIBRARY_TARGETS)
set(FABRICA_TEST_TARGETS)

# catch2 (tests)
if(PROJECT_IS_TOP_LEVEL)
  find_package(Catch2 CONFIG REQUIRED)
  list(APPEND FABRICA_TEST_TARGETS Catch2::Catch2WithMain)
endif()
