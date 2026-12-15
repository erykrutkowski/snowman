add_executable(test-dataflow dataflow.cpp)
target_link_libraries(test-dataflow nc ${NC_QT_CORE})
add_test(NAME dataflow COMMAND test-dataflow)

add_executable(test-printer printer.cpp)
target_link_libraries(test-printer nc ${NC_QT_CORE})
add_test(NAME printer COMMAND test-printer)
