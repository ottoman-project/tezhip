// Tezhip's sample gate: <tchar.h>. The compat windows.h builds as UNICODE and defines TCHAR and _T
// (wide); this header adds nothing beyond it.
#pragma once
#include <windows.h>
#ifndef _TEXT
#define _TEXT(text) L##text
#endif
