/* What a C compiler of today doesn't write but the game has. Read with program.c. */
    .set noreorder
    .set noat
    .text
    .globl _start
    .type _start, @function
_start:                      # sets the main thread up as the game's start does, then waits for the end
    lui     $4, %hi(_gp)
    addiu   $4, $4, %lo(_gp)
    move    $28, $4
    lui     $5, 0x01F6
    lui     $6, 0x000A
    move    $7, $0
    move    $8, $0
    addiu   $3, $0, 60       # SetupThread
    syscall
    move    $29, $2
    jal     test_main
    nop
    lui     $16, %hi(finished)
    sw      $2, %lo(finished)($16)
1:  lui     $2, 0x1000
    b       1b
    nop
    .size _start, . - _start

    .balign 16
    .globl mw_switch
    .type mw_switch, @function
mw_switch:                   # nothing in the delay slots, the bounds first
    sltiu   $1, $4, 5
    beqz    $1, 9f
    nop
    lui     $2, %hi(table_a)
    sll     $3, $4, 2
    addiu   $2, $2, %lo(table_a)
    addu    $2, $2, $3
    lw      $2, 0($2)
    jr      $2
    nop
10: b       8f
    addiu   $2, $5, 100
11: b       8f
    addiu   $2, $5, 200
12: b       8f
    addiu   $2, $5, 300
14: b       8f
    addiu   $2, $5, 400
9:  addiu   $2, $0, 7
8:  jr      $31
    nop
    .size mw_switch, . - mw_switch
    .section .rodata
    .balign 16
table_a: .word 10b, 11b, 12b, 11b, 14b
    .text

    .balign 16
    .globl mw_switch_from_3
    .type mw_switch_from_3, @function
mw_switch_from_3:            # the first case is not 0; the table's address is split over the load
    daddu   $7, $4, $0
    addiu   $3, $7, -3
    sltiu   $1, $3, 4
    beqz    $1, 9f
    nop
    sll     $3, $3, 2
    lui     $1, %hi(table_b)
    addu    $1, $1, $3
    lw      $3, %lo(table_b)($1)
    jr      $3
    nop
20: b       8f
    xori    $2, $5, 0x11
21: b       8f
    xori    $2, $5, 0x22
22: b       8f
    xori    $2, $5, 0x44
23: b       8f
    xori    $2, $5, 0x88
9:  addiu   $2, $0, 9
8:  jr      $31
    nop
    .size mw_switch_from_3, . - mw_switch_from_3
    .section .rodata
    .balign 16
table_b: .word 20b, 21b, 22b, 23b
    .text

    .balign 16
    .globl mw_masked
    .type mw_masked, @function
mw_masked:                   # no bounds: the number cannot be larger
    andi    $4, $4, 3
    sll     $4, $4, 2
    lui     $2, %hi(table_c)
    addiu   $2, $2, %lo(table_c)
    addu    $2, $4, $2
    lw      $2, 0($2)
    jr      $2
    nop
30: jr      $31
    addiu   $2, $0, 1
31: jr      $31
    addiu   $2, $0, 6
32: jr      $31
    addiu   $2, $0, 11
33: jr      $31
    addiu   $2, $0, 16
    .size mw_masked, . - mw_masked
    .section .rodata
    .balign 16
table_c: .word 30b, 31b, 32b, 33b
    .text

    .balign 16
    .globl tail
    .type tail, @function
tail:                        # goes on to a function whose address is in memory only; the list has it inside this one
    lui     $25, %hi(pointer)
    lw      $25, %lo(pointer)($25)
    jr      $25
    addiu   $4, $4, 1
    nop
    .balign 16
hidden:
    sll     $2, $4, 1
    addu    $2, $2, $4
    jr      $31
    addiu   $2, $2, 1
    .word   0x4AFFFFFF       # never reached, and no instruction
    .size tail, . - tail
    .data
    .balign 4
pointer: .word hidden
    .globl finished
finished: .word 0
    .text

    .balign 16
    .globl quad
    .type quad, @function
quad:                        # the 128-bit registers
    lq      $8, 0($4)
    addiu   $9, $0, 1
    pextlw  $9, $9, $9
    pcpyld  $9, $9, $9
    paddw   $8, $8, $9
    sq      $8, 0($5)
    lw      $2, 0($5)
    lw      $3, 4($5)
    addu    $2, $2, $3
    lw      $3, 8($5)
    addu    $2, $2, $3
    lw      $3, 12($5)
    jr      $31
    addu    $2, $2, $3
    .size quad, . - quad

    /* VU1: a packet as RenderWare keeps them */
    .data
    .balign 16
    .word   0x60000002, 0, 0x4A030000, 0x8000033C
    .word   0x000002FF, 0x8000033C, 0x400002FF, 0x8000033C
    .word   0x000002FF, 0, 0, 0
