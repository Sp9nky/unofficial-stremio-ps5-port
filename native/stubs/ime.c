// Link stub for libSceIme, the console's keyboard without a text box of its own (gl/ime.cpp), which the payload SDK has no
// stub for. Built and used like videodec2.c; ps5_modules.c loads the module. Only the names matter.
void sceImeOpen(void) {}
void sceImeUpdate(void) {}
void sceImeClose(void) {}
