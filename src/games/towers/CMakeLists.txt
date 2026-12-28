puzzle(towers
  DISPLAYNAME "Towers"
  DESCRIPTION "Tower-placing Latin square puzzle"
  OBJECTIVE "Complete the latin square of towers in accordance with \
the clues.")
solver(towers ${PUZZLES_CORE_DIR}/latin.cpp)

export_variables_to_parent_scope()
