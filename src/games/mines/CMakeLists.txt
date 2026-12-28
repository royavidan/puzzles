puzzle(mines
  DISPLAYNAME "Mines"
  DESCRIPTION "Mine-finding puzzle"
  OBJECTIVE "Find all the mines without treading on any of them.")
cliprogram(mineobfusc mines.cpp COMPILE_DEFINITIONS STANDALONE_OBFUSCATOR)

export_variables_to_parent_scope()
