# Mutation testing with Mull 0.40 and clang 19; mull.yml says what is mutated. The same file in several repos: change it in all or in none.
#   cmake --build b --target mutants                             everything
#   MUTANTS_SINCE=origin/main cmake --build b --target mutants   only the lines changed since then
# A second build tree in BIN holds every mutant; ctest runs each of its test programs under Mull. A mutant is caught when any of them fails.
# MIN: the lowest share caught, in percent, that passes. One mutant at a time, because tests that write the same file disturb each other;
# two seconds for the quickest test, because on a busy machine Mull's 30 ms cut off good runs and count them as caught.
# --timeout is for the unchanged program, which otherwise gets 3 s. A program that takes over about 2 s is better left out with
# set_target_properties(<test> PROPERTIES TEST_LAUNCHER "").
file(READ mull.yml config)
if(DEFINED ENV{MUTANTS_SINCE})
    string(APPEND config "\ngitDiffRef: $ENV{MUTANTS_SINCE}\ngitProjectRoot: ${CMAKE_CURRENT_BINARY_DIR}\n")
endif()
file(WRITE ${BIN}/mull.yml "${config}")
set(ENV{MULL_CONFIG} ${BIN}/mull.yml)
# Mull looks through all files that git does not ignore, and finds no change at all, without a word, when one vanishes meanwhile: hide the build
file(WRITE ${BIN}/.gitignore "*\n")
file(REMOVE ${BIN}/mutants.sqlite ${BIN}/cache.sqlite)
file(WRITE ${BIN}/settings.cmake "
set(CMAKE_C_COMPILER clang-19 CACHE STRING \"\")
set(CMAKE_C_FLAGS \"-O2 -g -grecord-command-line -fpass-plugin=/usr/lib/mull-ir-frontend-19\" CACHE STRING \"\")
set(CMAKE_TEST_LAUNCHER mull-runner --cache-path ${BIN}/cache.sqlite --no-output --allow-surviving --workers 1 --timeout 60000 --minimum-timeout 2000
    --reporters SQLite --report-dir ${BIN} --report-name mutants CACHE STRING \"\")\n")
execute_process(COMMAND ${CMAKE_COMMAND} --fresh -C ${BIN}/settings.cmake -S . -B ${BIN} OUTPUT_QUIET COMMAND_ERROR_IS_FATAL ANY)
# --clean-first: the mutants are compiled in, and no build tool knows that mull.yml changed
execute_process(COMMAND ${CMAKE_COMMAND} --build ${BIN} --clean-first COMMAND_ERROR_IS_FATAL ANY)
execute_process(COMMAND ${CMAKE_CTEST_COMMAND} --test-dir ${BIN} --output-on-failure COMMAND_ERROR_IS_FATAL ANY)
if(NOT EXISTS ${BIN}/mutants.sqlite AND DEFINED ENV{MUTANTS_SINCE})
    message(STATUS "No mutant in the lines changed since $ENV{MUTANTS_SINCE}")
    return()
endif()
execute_process(COMMAND mull-reporter --no-output --mutation-score-threshold ${MIN} ${BIN}/mutants.sqlite COMMAND_ERROR_IS_FATAL ANY)
