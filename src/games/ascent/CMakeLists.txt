puzzle(ascent
  DISPLAYNAME "Ascent"
  DESCRIPTION "Path-finding puzzle"
  OBJECTIVE "Place each number once to create a path.")
solver(ascent ${PUZZLES_CORE_DIR}/matching.cpp)

export_variables_to_parent_scope()
