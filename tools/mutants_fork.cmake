# Run tools/mutants.cmake (shared, kept identical between repositories) on the fork's own
# lines only: those changed since the upstream commit the fork starts from.  Upstream's
# code in the files mull.yml names is not this repository's to test.
if(NOT DEFINED ENV{MUTANTS_SINCE})
    set(ENV{MUTANTS_SINCE} 0080ff6e81ce5568991f5fc267feaa55b2ef9281)
endif()
include(${CMAKE_CURRENT_LIST_DIR}/mutants.cmake)
