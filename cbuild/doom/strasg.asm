; Struct assignment helper the compiler calls for structs of 28 bytes or more: copy A6 bytes (a multiple of 4)
; from B4 to A4. Like TI's __c6xabi_strasgi_64plus it may only change A30, A31, B30 and B31; unlike TI's it uses
; no SPLOOP (our simulator has none), and it can be interrupted between words.
        .sect   ".text"
        .global __c6xabi_strasgi_64plus
__c6xabi_strasgi_64plus:
        MV      .L1     A4, A30             ; destination
||      SHR     .S2X    A6, 2, B31          ; words
        MV      .L2     B4, B30             ; source
||      SUB     .S2     B31, 2, B31         ; the loop below runs (B31 + 2) times
copy:
        LDW     .D2T1   *B30++, A31
        BDEC    .S2     copy, B31
        NOP     3
        STW     .D1T1   A31, *A30++         ; the word loaded 5 cycles ago
        NOP
        B       .S2     B3
        NOP     5
