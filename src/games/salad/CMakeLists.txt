puzzle(salad
  DISPLAYNAME "Salad"
  DESCRIPTION "Pseudo-Latin square puzzle"
  OBJECTIVE "Place each character once in every row and column. Some squares remain empty.")
solver(salad ${PUZZLES_CORE_DIR}/latin.cpp)

export_variables_to_parent_scope()
