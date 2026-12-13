if(NOT DEFINED ARCHIVE_PATH)
    message(FATAL_ERROR "Falta ARCHIVE_PATH")
endif()
set(ROOT "${CMAKE_CURRENT_LIST_DIR}")
file(GLOB SOURCES RELATIVE "${ROOT}" "${ROOT}/*.c" "${ROOT}/*.h"
     "${ROOT}/*.md" "${ROOT}/*.pdf" "${ROOT}/*.sh")
file(GLOB_RECURSE INPUTS RELATIVE "${ROOT}" "${ROOT}/cenarios/*"
     "${ROOT}/tests/*.py" "${ROOT}/tests/*.supp" "${ROOT}/resultados/*")
get_filename_component(DEST "${ARCHIVE_PATH}" DIRECTORY)
file(MAKE_DIRECTORY "${DEST}")
execute_process(COMMAND "${CMAKE_COMMAND}" -E tar cf "${ARCHIVE_PATH}" --format=zip --
    CMakeLists.txt archive.cmake .gitignore .gitattributes ${SOURCES} ${INPUTS}
    WORKING_DIRECTORY "${ROOT}" COMMAND_ERROR_IS_FATAL ANY)
message(STATUS "ZIP criado: ${ARCHIVE_PATH}")
