puzzle(pearl
  DISPLAYNAME "Pearl"
  DESCRIPTION "Loop-drawing puzzle"
  OBJECTIVE "Draw a single closed loop, given clues about corner and \
straight squares.")
solver(pearl)
cliprogram(pearlbench pearl.cpp COMPILE_DEFINITIONS STANDALONE_SOAK_TEST)

export_variables_to_parent_scope()
