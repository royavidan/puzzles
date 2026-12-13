puzzle(spokes
  DISPLAYNAME "Spokes"
  DESCRIPTION "Wheel-connecting puzzle"
  OBJECTIVE "Connect all hubs using horizontal, vertical and diagonal lines.")
solver(spokes ${PUZZLES_CORE_DIR}/dsf.cpp)

export_variables_to_parent_scope()
