#pragma once
void Sleep(unsigned);
static inline int usleep(unsigned microseconds) { Sleep((microseconds + 999) / 1000); return 0; }
static inline unsigned sleep(unsigned seconds) { Sleep(seconds * 1000); return 0; }
