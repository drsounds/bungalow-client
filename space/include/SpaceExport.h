#ifndef SPACE_EXPORT_H
#define SPACE_EXPORT_H

// Space can be built as a DLL (BUNGALOW_SHARED_LIBS). Its functions are
// exported wholesale (WINDOWS_EXPORT_ALL_SYMBOLS), but static data that code
// outside the DLL reads or writes must be declared dllimport there, so such
// declarations are marked SPACE_DATA. SPACE_SHARED is set for everything that
// links the Space DLL, SPACE_BUILDING only while building it.
#if defined(_WIN32) && defined(SPACE_SHARED)
#  if defined(SPACE_BUILDING)
#    define SPACE_DATA __declspec(dllexport)
#  else
#    define SPACE_DATA __declspec(dllimport)
#  endif
#else
#  define SPACE_DATA
#endif

#endif
