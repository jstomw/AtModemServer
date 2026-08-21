cmake_minimum_required(VERSION 3.16)

project(AtModemServer LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_compile_options(-Wall -Wextra)

include(GNUInstallDirs)
find_package(Threads REQUIRED)

add_executable(AtModemServer main.cpp)

target_link_libraries(AtModemServer PRIVATE Threads::Threads)

install(TARGETS AtModemServer
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)

#тестовый файл с правилами
configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/rules.txt"
    "${CMAKE_CURRENT_BINARY_DIR}/rules.txt"
    COPYONLY
)
