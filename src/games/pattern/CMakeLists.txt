puzzle(pattern
  DISPLAYNAME "Pattern"
  DESCRIPTION "Pattern puzzle"
  OBJECTIVE "Fill in the pattern in the grid, given only the lengths \
of runs of black squares.")
solver(pattern)
cliprogram(patternpicture pattern.cpp
  COMPILE_DEFINITIONS STANDALONE_PICTURE_GENERATOR)

export_variables_to_parent_scope()
