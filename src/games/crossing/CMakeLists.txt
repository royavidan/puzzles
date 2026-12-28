puzzle(crossing
  DISPLAYNAME "Crossing"
  DESCRIPTION "Number crossword puzzle"
  OBJECTIVE "Place each number from the list into the crossword.")
solver(crossing ${PUZZLES_CORE_DIR}/dsf.cpp)

export_variables_to_parent_scope()
