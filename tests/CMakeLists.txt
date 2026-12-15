add_executable(test-dataflow dataflow.cpp)
target_link_libraries(test-dataflow nc ${NC_QT_CORE})
add_test(NAME dataflow COMMAND test-dataflow)

add_executable(test-printer printer.cpp)
target_link_libraries(test-printer nc ${NC_QT_CORE})
add_test(NAME printer COMMAND test-printer)

add_executable(test-instructions instructions.cpp)
target_link_libraries(test-instructions nc ${NC_QT_CORE})
add_test(NAME instructions COMMAND test-instructions)

if(CMAKE_VERSION VERSION_LESS 3.12)
    find_package(PythonInterp 3.8 QUIET)
    set(Python3_EXECUTABLE "${PYTHON_EXECUTABLE}")
else()
    find_package(Python3 3.8 QUIET COMPONENTS Interpreter)
endif()
if(Python3_EXECUTABLE)
    add_test(NAME images COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/images.py" $<TARGET_FILE:nocode>)
    if(NC_ENABLE_MIPS)
        add_test(NAME mips COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/mips.py" $<TARGET_FILE:nocode>)
    endif()
else()
    message(STATUS "Python 3.8 or newer is needed for the executable image tests")
endif()

if(Python3_EXECUTABLE AND CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT CMAKE_CROSSCOMPILING
        AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|amd64|AMD64)$" AND CMAKE_SIZEOF_VOID_P EQUAL 8
        AND CMAKE_C_COMPILER_ID MATCHES "GNU|Clang" AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    add_test(NAME corpus COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/corpus.py"
        $<TARGET_FILE:nocode> "${CMAKE_C_COMPILER}" "${CMAKE_CXX_COMPILER}" "${CMAKE_CURRENT_BINARY_DIR}/corpus")
endif()
