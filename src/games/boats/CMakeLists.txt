puzzle(boats
  DISPLAYNAME "Boats"
  DESCRIPTION "Boat-placing puzzle"
  OBJECTIVE "Find the fleet in the grid.")
solver(boats ${PUZZLES_CORE_DIR}/dsf.cpp)

export_variables_to_parent_scope()
