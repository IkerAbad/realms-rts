# Error report (G3): a provoked crash (--crash-at) must leave in REPORT_DIR a
# report with report.txt, realms.log and match.rep, and the replay must play back
# up to the tick of the crash. Usage: cmake -DREALMS=<realms> -DDATA=<data> -DREPORT_DIR=<dir>
# -P CheckCrashReport.cmake
file(REMOVE_RECURSE "${REPORT_DIR}")
execute_process(
    COMMAND "${REALMS}" --data "${DATA}" --headless --ticks 400 --record "${REPORT_DIR}/no_crash.rep"
            --crash-at 200 --report-dir "${REPORT_DIR}"
    RESULT_VARIABLE crash_result)
if(crash_result EQUAL 0)
    message(FATAL_ERROR "the provoked crash did not make realms fail")
endif()
file(GLOB reports "${REPORT_DIR}/report-*")
list(LENGTH reports count)
if(NOT count EQUAL 1)
    message(FATAL_ERROR "one report was expected in ${REPORT_DIR} and there are ${count}")
endif()
foreach(f report.txt realms.log match.rep)
    if(NOT EXISTS "${reports}/${f}")
        message(FATAL_ERROR "${f} is missing from the report")
    endif()
endforeach()
file(READ "${reports}/report.txt" text)
if(NOT text MATCHES "Tick: 200")
    message(FATAL_ERROR "the report does not give the tick of the crash:\n${text}")
endif()
execute_process(COMMAND "${REALMS}" --verify-replay "${reports}/match.rep" RESULT_VARIABLE verify_result)
if(NOT verify_result EQUAL 0)
    message(FATAL_ERROR "the replay of the report does not play back")
endif()
