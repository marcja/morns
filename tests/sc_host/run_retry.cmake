#: Title        : tests/sc_host/run_retry.cmake
#: Author       : "Marc Jacobs" <github@marcja.com>
#: Description  : Runs a command up to ATTEMPTS times and passes if any run passes.
#: Belongs here : The retry policy for sc_host_polyperc (ticket #142).
#: Not here     : Test logic (-> sc_host_test.cpp); the onset tolerances (-> sc_host_test.cpp).
#: Loaded by    : CTest, as `cmake -DATTEMPTS=n -DCMD=<exe;args> -P run_retry.cmake`.
#
# sclang and the World are separate processes paced by the wall clock, so a
# starved machine can stall one for a second, which no tolerance can absorb
# (2 of 25 runs under `yes` x 2*ncpu: a note 0.3 s late). A real timing
# regression fails every attempt, so it still fails here.
if(NOT ATTEMPTS)
  set(ATTEMPTS 3)
endif()
foreach(attempt RANGE 1 ${ATTEMPTS})
  execute_process(COMMAND ${CMD} RESULT_VARIABLE rc)
  if(rc EQUAL 0)
    if(attempt GREATER 1)
      message(STATUS "passed on attempt ${attempt} of ${ATTEMPTS}")
    endif()
    return()
  endif()
  message(STATUS "attempt ${attempt} of ${ATTEMPTS} failed (exit ${rc})")
endforeach()
message(FATAL_ERROR "failed all ${ATTEMPTS} attempts")
