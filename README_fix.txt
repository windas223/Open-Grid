Fix for v28 build errors - unzip over the project root (after v28), overwrite, rebuild. No Projucer re-save needed.
- Unresolved registerV27Modules: SGModulesV27.cpp is now compiled inside SGEngine.cpp (it was missing from the
  Visual Studio project because the .jucer was not re-saved). In the .jucer it is now compile="0" so a re-save stays correct.
- "=": double -> _Ty conversion: SGModulesV24.cpp (Scanned cos/sin tables) now casts to float.
