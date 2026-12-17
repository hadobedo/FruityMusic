// The two kernel calls passthru.c makes, for tests/passthru_stall.c (the SDK's header is for the console only).
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>
int kernel_proc_copyout(pid_t pid, intptr_t addr, void *buf, size_t len);
int kernel_proc_copyin(pid_t pid, const void *buf, intptr_t addr, size_t len);
