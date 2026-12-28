puzzle(sticks
  DISPLAYNAME "Sticks"
  DESCRIPTION "Line-drawing puzzle"
  OBJECTIVE "Fill in the grid with horizontal and vertical line segments.")
solver(sticks ${PUZZLES_CORE_DIR}/dsf.cpp)

export_variables_to_parent_scope()
