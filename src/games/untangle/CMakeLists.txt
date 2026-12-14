puzzle(untangle
  DISPLAYNAME "Untangle"
  DESCRIPTION "Planar graph layout puzzle"
  OBJECTIVE "Reposition the points so that the lines do not cross.")
guiprogram(grapheditor untangle.cpp
  COMPILE_DEFINITIONS EDITOR)

export_variables_to_parent_scope()
