puzzle(unequal
  DISPLAYNAME "Unequal"
  DESCRIPTION "Latin square puzzle"
  OBJECTIVE "Complete the latin square in accordance with the > signs.")
solver(unequal ${PUZZLES_CORE_DIR}/latin.cpp)

export_variables_to_parent_scope()
