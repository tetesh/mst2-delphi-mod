/* Link-only stub for libDebugTrace.so — never packaged.
 * Only the soname/NEEDED entry matters at link time; runtime resolves
 * the real library on the target. Symbols are placeholders so the stub
 * also satisfies accidental direct references. */
int DTS_Client_Set_Dt_Level(void) { return 0; }
int DTS_Client_Get_Frontend(void) { return 0; }
int DTS_Client_PreInit(void) { return 0; }
int DTS_Client_Deinit(void) { return 0; }
int DTS_Client_Is_Properly_Initialized(void) { return 0; }
