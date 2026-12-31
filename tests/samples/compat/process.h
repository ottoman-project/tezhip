/* The C runtime's threads for the samples (tests/samples/README.md): _beginthreadex over the runtime's CreateThread. */
#ifndef TEZHIP_SAMPLES_PROCESS_H
#define TEZHIP_SAMPLES_PROCESS_H
#include <windows.h>

inline uintptr_t _beginthreadex(void *security, unsigned stack, unsigned (*routine)(void *), void *parameter, unsigned flags, unsigned *id) {
    struct Start { unsigned (*routine)(void *); void *parameter; };
    DWORD thread = 0;
    HANDLE handle = CreateThread((LPSECURITY_ATTRIBUTES)security, stack, [](LPVOID raw) -> DWORD {
        Start start = *(Start *)raw;
        delete (Start *)raw;
        return start.routine(start.parameter);
    }, new Start{routine, parameter}, flags, &thread);
    if (id) *id = thread;
    return (uintptr_t)handle;
}

#endif
