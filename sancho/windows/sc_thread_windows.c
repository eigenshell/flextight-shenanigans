/* SPDX-License-Identifier: GPL-2.0-or-later */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdint.h>

#include "sc_thread.h"

typedef char
  an_srw_lock_is_one_pointer[sizeof(SRWLOCK) == sizeof(void*) ? 1 : -1];
typedef char a_condition_variable_is_one_pointer
  [sizeof(CONDITION_VARIABLE) == sizeof(void*) ? 1 : -1];

static SRWLOCK* slim_lock_of(sc_lock* lock) {
  return (SRWLOCK*)&lock->slim_reader_writer_lock;
}

static CONDITION_VARIABLE* condition_of(sc_lock* lock) {
  return (CONDITION_VARIABLE*)&lock->condition_variable;
}

void sc_lock_init(sc_lock* lock, const char* name, sc_lock_nesting nesting) {
  (void)name;
  (void)nesting;
  InitializeSRWLock(slim_lock_of(lock));
  InitializeConditionVariable(condition_of(lock));
}

void sc_lock_destroy(sc_lock* lock) { (void)lock; }

void sc_lock_take(sc_lock* lock) {
  AcquireSRWLockExclusive(slim_lock_of(lock));
}

void sc_lock_give(sc_lock* lock) {
  ReleaseSRWLockExclusive(slim_lock_of(lock));
}

void sc_lock_wait(sc_lock* lock, uint32_t timeout_ms) {
  const ULONG held_exclusively = 0;
  SleepConditionVariableSRW(condition_of(lock), slim_lock_of(lock),
                            (DWORD)timeout_ms, held_exclusively);
}

void sc_lock_wake(sc_lock* lock) {
  WakeAllConditionVariable(condition_of(lock));
}

static DWORD WINAPI run_thread(LPVOID context) {
  sc_thread* thread = context;
  thread->function(thread->argument);
  return 0;
}

int32_t sc_thread_start(sc_thread* thread, void (*function)(void* argument),
                        void* argument) {
  thread->function = function;
  thread->argument = argument;
  thread->thread_handle = CreateThread(NULL, 0, run_thread, thread, 0, NULL);
  if(thread->thread_handle == NULL) return -1;
  return 0;
}

void sc_thread_join(sc_thread* thread) {
  if(thread->thread_handle == NULL) return;
  WaitForSingleObject(thread->thread_handle, INFINITE);
  CloseHandle(thread->thread_handle);
  thread->thread_handle = NULL;
}
