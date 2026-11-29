# cmake -DDUMPBIN=... -DPLUGIN=... -P check_no_mf_imports.cmake
#
# Fails when PLUGIN imports a Media Foundation DLL at load time. Windows N/KN
# has none, so such a plugin cannot load there and nothing plays. Delay-loaded
# imports are fine — they are listed after "delay load imports".
foreach(_v DUMPBIN PLUGIN)
    if(NOT DEFINED ${_v})
        message(FATAL_ERROR "check_no_mf_imports: ${_v} not set")
    endif()
endforeach()

execute_process(COMMAND "${DUMPBIN}" /nologo /imports "${PLUGIN}"
                OUTPUT_VARIABLE _out RESULT_VARIABLE _rc)
if(NOT _rc EQUAL 0)
    message(FATAL_ERROR "check_no_mf_imports: dumpbin /imports ${PLUGIN} failed (${_rc})")
endif()

string(FIND "${_out}" "delay load imports" _delay_at)
if(_delay_at GREATER -1)
    string(SUBSTRING "${_out}" 0 ${_delay_at} _load_time)
    string(SUBSTRING "${_out}" ${_delay_at} -1 _delayed)
else()
    set(_load_time "${_out}")
    set(_delayed "")
endif()
string(TOLOWER "${_load_time}" _load_time)
string(TOLOWER "${_delayed}" _delayed)
string(REPLACE "\r" "" _load_time "${_load_time}")

foreach(_mf mf mfplat mfreadwrite mfcore evr)
    if(_load_time MATCHES "\n +${_mf}\\.dll\n")
        message(FATAL_ERROR "${PLUGIN} imports ${_mf}.dll at load time — "
                            "it would not load on Windows N/KN (no Media Foundation)")
    endif()
endforeach()
if(NOT _delayed MATCHES "mfplat\\.dll")
    message(FATAL_ERROR "${PLUGIN}: no delay-loaded mfplat.dll — not the build this check expects")
endif()
message(STATUS "${PLUGIN}: Media Foundation only delay-loaded")
