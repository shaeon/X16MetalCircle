/*
 * cpu_unity.c - one translation unit for the 65C02 core and the memory map.
 *
 * Every instruction does 1-4 memory accesses through read6502()/write6502().
 * With the two files compiled separately these are real calls; in a single
 * translation unit the compiler can inline the RAM/ROM fast paths into the
 * instruction handlers, which is worth ~20-30 % on a Cortex-A53.
 * (The Makefile builds this file instead of cpu/fake6502.c and memory.c.)
 */
#include "memory.c"
#define brk fake6502_brk   /* fake6502 has a static brk(); libc declares another one */
#include "cpu/fake6502.c"
#include "cpu_fast.inc"
