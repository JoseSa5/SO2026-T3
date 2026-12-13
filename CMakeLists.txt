cmake_minimum_required(VERSION 3.25)
project(OSSIM C)
set(CMAKE_C_STANDARD 11)
add_compile_options(-Wall -Wextra -Wno-unused-parameter)
find_package(Threads REQUIRED)
add_executable(ossim ossim.c queue.c scheduler.c virtmem.c)
target_link_libraries(ossim PRIVATE Threads::Threads)
add_executable(application application.c burst_queue.c)

# Criar o ZIP com os ficheiros atuais, sem incluir a compilacao.
set(OSSIM_ARCHIVE_NAME "entrega.zip" CACHE STRING "Nome do ZIP")
set(OSSIM_ARCHIVE_DIR "${CMAKE_BINARY_DIR}" CACHE PATH "Pasta do ZIP")
add_custom_target(archive
    COMMAND ${CMAKE_COMMAND} "-DARCHIVE_PATH=${OSSIM_ARCHIVE_DIR}/${OSSIM_ARCHIVE_NAME}"
            -P "${CMAKE_SOURCE_DIR}/archive.cmake"
    VERBATIM)
