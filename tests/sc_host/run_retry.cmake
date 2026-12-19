#: Title        : tests/sc_host/run_retry.cmake
#: Author       : "Marc Jacobs" <github@marcja.com>
#: Description  : Runs a command up to ATTEMPTS times and passes if any run passes.
#: Belongs here : The retry policy for sc_host_polyperc (ticket #142).
#: Not here     : Test logic (-> sc_host_test.cpp); the onset tolerances (-> sc_host_test.cpp).
#: Loaded by    : CTest, as `cmake -DATTEMPTS=n -DCMD=<exe;args> -P run_retry.cmake`.
#
# sclang and the World are separate processes paced by the wall clock, so a
# starved machine can stall one for a second, which no tolerance can absorb
# (2 of 25 runs under `yes` x 2*ncpu: a note 0.3 s late). The test passes when
# 2 of up to 3 attempts pass, so a real timing regression, which fails nearly
# every attempt, still fails. A run that needed a retry prints
# `RETRIED sc_host_polyperc` so it can be found with grep.
if(NOT ATTEMPTS)
  set(ATTEMPTS 3)
endif()
set(passes 0)
set(fails 0)
foreach(attempt RANGE 1 ${ATTEMPTS})
  execute_process(COMMAND ${CMD} RESULT_VARIABLE rc)
  if(rc EQUAL 0)
    math(EXPR passes "${passes} + 1")
  else()
    math(EXPR fails "${fails} + 1")
    message(STATUS "RETRIED sc_host_polyperc: attempt ${attempt} of ${ATTEMPTS} failed (exit ${rc})")
  endif()
  if(passes EQUAL 2)
    return()
  endif()
  if(fails GREATER 1)
    break()
  endif()
endforeach()
message(FATAL_ERROR "sc_host_polyperc: ${passes} passes, ${fails} failures; need 2 of ${ATTEMPTS}")
