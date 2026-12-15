add_executable(test-dataflow dataflow.cpp)
target_link_libraries(test-dataflow nc ${NC_QT_CORE})
add_test(NAME dataflow COMMAND test-dataflow)
