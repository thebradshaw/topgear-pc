// Fibers: Windows fibers, or ucontext elsewhere.

// _longjmp between fiber stacks is the point here: glibc's fortified longjmp (on by default
// in some distributions' compilers) takes that for stack smashing and aborts.
#if !defined(_WIN32) && defined(_FORTIFY_SOURCE)
#undef _FORTIFY_SOURCE
#endif

#include <stddef.h>
#include <stdlib.h>

#include "fiber.h"

#ifdef _WIN32
#include <windows.h>

struct TgFiber {
  void* handle;
  void* caller;
  TgFiberFn* fn;
  void* arg;
  bool done;
};

static TgFiber* g_current;

static VOID CALLBACK entry(LPVOID p) {
  TgFiber* f = p;
  f->fn(f->arg);
  f->done = true;
  SwitchToFiber(f->caller);
}

TgFiber* tg_fiber_create(TgFiberFn* fn, void* arg, size_t stack_size) {
  TgFiber* f = calloc(1, sizeof *f);
  f->fn = fn;
  f->arg = arg;
  f->handle = CreateFiber(stack_size, entry, f);
  return f;
}

void tg_fiber_destroy(TgFiber* f) {
  DeleteFiber(f->handle);
  free(f);
}

bool tg_fiber_resume(TgFiber* f) {
  if(f->done) return false;
  // The caller is the fiber that's running: another one of ours, or the thread itself
  // (made a fiber the first time).
  static void* thread_fiber;
  if(g_current == NULL && thread_fiber == NULL) thread_fiber = ConvertThreadToFiber(NULL);
  TgFiber* prev = g_current;
  f->caller = prev != NULL ? prev->handle : thread_fiber;
  g_current = f;
  SwitchToFiber(f->handle);
  g_current = prev;
  return !f->done;
}

void tg_fiber_yield(void) { SwitchToFiber(g_current->caller); }

#else
// ucontext only sets up a fiber's stack and enters it the first time. Switching after
// that uses sigsetjmp/siglongjmp without saving the signal mask: swapcontext saves and
// restores it with a system call on every switch, and Top Gear 2's menus switch fibers
// tens of thousands of times a frame.
#include <setjmp.h>
#include <ucontext.h>

struct TgFiber {
  sigjmp_buf inside;   // where the fiber yielded
  sigjmp_buf outside;  // where tg_fiber_resume was called
  ucontext_t start;
  void* stack;
  TgFiberFn* fn;
  void* arg;
  bool started, done;
};

static TgFiber* g_current;

static void entry(void) {
  TgFiber* f = g_current;
  f->fn(f->arg);
  f->done = true;
  siglongjmp(f->outside, 1);  // never returns here
}

TgFiber* tg_fiber_create(TgFiberFn* fn, void* arg, size_t stack_size) {
  TgFiber* f = calloc(1, sizeof *f);
  f->fn = fn;
  f->arg = arg;
  f->stack = malloc(stack_size);
  getcontext(&f->start);
  f->start.uc_stack.ss_sp = f->stack;
  f->start.uc_stack.ss_size = stack_size;
  f->start.uc_link = NULL;
  makecontext(&f->start, entry, 0);
  return f;
}

void tg_fiber_destroy(TgFiber* f) {
  free(f->stack);
  free(f);
}

bool tg_fiber_resume(TgFiber* f) {
  if(f->done) return false;
  TgFiber* prev = g_current;
  g_current = f;
  if(sigsetjmp(f->outside, 0) == 0) {
    if(f->started) siglongjmp(f->inside, 1);
    f->started = true;
    setcontext(&f->start);
  }
  // Back from the fiber: it yielded or finished.
  g_current = prev;
  return !f->done;
}

void tg_fiber_yield(void) {
  TgFiber* f = g_current;
  if(sigsetjmp(f->inside, 0) == 0) siglongjmp(f->outside, 1);
}
#endif

bool tg_fiber_active(void) { return g_current != NULL; }
