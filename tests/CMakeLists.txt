add_executable(unit_tests unit_tests.cpp)
target_link_libraries(unit_tests PRIVATE logicforge)
add_test(NAME unit COMMAND unit_tests)

add_executable(equiv_tests equiv_tests.cpp)
target_link_libraries(equiv_tests PRIVATE logicforge)
add_test(NAME equiv COMMAND equiv_tests ${CMAKE_CURRENT_SOURCE_DIR}/designs)

add_executable(qor_regress qor_regress.cpp)
target_link_libraries(qor_regress PRIVATE logicforge)
add_test(NAME qor COMMAND qor_regress ${CMAKE_CURRENT_SOURCE_DIR}/designs ${CMAKE_CURRENT_SOURCE_DIR}/golden/qor.txt)

add_executable(aig_builder_tests aig_builder_tests.cpp)
target_link_libraries(aig_builder_tests PRIVATE logicforge_aig)
add_test(NAME aig_builder COMMAND aig_builder_tests)

add_executable(aig_conversion_tests aig_conversion_tests.cpp)
target_link_libraries(aig_conversion_tests PRIVATE logicforge_aig)
add_test(NAME aig_conversion COMMAND aig_conversion_tests)

add_executable(aig_equivalence_tests aig_equivalence_tests.cpp)
target_link_libraries(aig_equivalence_tests PRIVATE logicforge_aig)
add_test(NAME aig_equivalence COMMAND aig_equivalence_tests ${CMAKE_CURRENT_SOURCE_DIR}/designs)

add_executable(aig_optimization_tests aig_optimization_tests.cpp)
target_link_libraries(aig_optimization_tests PRIVATE logicforge_aig)
add_test(NAME aig_optimization COMMAND aig_optimization_tests)
