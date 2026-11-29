# cmake -DDUMPBIN=... -DLIBEXE=... -DDLL=... -DOUT=... -DMACHINE=x64|arm64 -P make_import_lib.cmake
#
# An import library for a DLL that shipped without one: its exports, by name,
# into a .def, then lib /def. FFmpeg exports by name only.
foreach(_v DUMPBIN LIBEXE DLL OUT MACHINE)
    if(NOT DEFINED ${_v})
        message(FATAL_ERROR "make_import_lib: ${_v} not set")
    endif()
endforeach()

execute_process(COMMAND "${DUMPBIN}" /nologo /exports "${DLL}"
                OUTPUT_VARIABLE _out RESULT_VARIABLE _rc)
if(NOT _rc EQUAL 0)
    message(FATAL_ERROR "make_import_lib: dumpbin /exports ${DLL} failed (${_rc})")
endif()

get_filename_component(_name "${DLL}" NAME)
set(_def "LIBRARY ${_name}\nEXPORTS\n")
set(_count 0)
string(REPLACE "\n" ";" _lines "${_out}")
foreach(_line IN LISTS _lines)
    # "    ordinal hint RVA      name"
    if(_line MATCHES "^ +[0-9]+ +[0-9A-Fa-f]+ +[0-9A-Fa-f]+ +([A-Za-z_][A-Za-z0-9_@?$]*)")
        string(APPEND _def "    ${CMAKE_MATCH_1}\n")
        math(EXPR _count "${_count} + 1")
    endif()
endforeach()
if(_count EQUAL 0)
    message(FATAL_ERROR "make_import_lib: no exports read from ${DLL}")
endif()

get_filename_component(_dir "${OUT}" DIRECTORY)
get_filename_component(_base "${OUT}" NAME_WE)
file(MAKE_DIRECTORY "${_dir}")
file(WRITE "${_dir}/${_base}.def" "${_def}")
execute_process(COMMAND "${LIBEXE}" /nologo "/def:${_dir}/${_base}.def" "/machine:${MACHINE}" "/out:${OUT}"
                RESULT_VARIABLE _rc)
if(NOT _rc EQUAL 0)
    message(FATAL_ERROR "make_import_lib: lib /def for ${_name} failed (${_rc})")
endif()
message(STATUS "${_name}: ${_count} exports -> ${OUT}")
