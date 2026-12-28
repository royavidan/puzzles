puzzle(keen
  DISPLAYNAME "Keen"
  DESCRIPTION "Arithmetic Latin square puzzle"
  OBJECTIVE "Complete the latin square in accordance with the \
arithmetic clues.")
solver(keen ${PUZZLES_CORE_DIR}/latin.cpp)

export_variables_to_parent_scope()
