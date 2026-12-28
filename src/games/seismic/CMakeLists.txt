puzzle(seismic
  DISPLAYNAME "Seismic"
  DESCRIPTION "Number placement puzzle"
  OBJECTIVE "Place numbers in each area, keeping enough distance between equal numbers.")
solver(seismic ${PUZZLES_CORE_DIR}/dsf.cpp)

export_variables_to_parent_scope()
