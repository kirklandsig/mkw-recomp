// The game's own AArch64 code run by an AArch64 host, in place of the lifted C (MKW_GUEST_NATIVE; guest_native.c).
#pragma once
#include <stdint.h>

#include "cpu.h"

extern int gn_on;                         // 1 from gn_install on: rt_dispatch runs guest addresses with gn_run
void gn_install(void);                    // after hostfn_seal, before the first guest code: patches .text and makes it executable
void gn_run(Cpu *c);                      // the guest function at c->pc, back when it returns
int gn_code_range(uintptr_t *lo, uintptr_t *hi);   // the modules' code (all of it, gaps included); 0 when off
int gn_wanted(void);                      // MKW_GUEST_NATIVE, before gn_install
int seqwatch_functions(uint64_t *out, int max);    // core/diag/seqwatch.c: the functions whose entry it watches
int rt_host_addresses(uint64_t *out, int max);     // cpu/dispatch.c: the registered host function addresses
