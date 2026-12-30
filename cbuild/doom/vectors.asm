; Interrupt service table for the FREEDOOM app: ISTP points here (1 KB aligned, 16 fetch packets of 32 bytes).
; INT15 (timer 1, event 40) -> dm_isr (audio, panel, clock); anything else unexpected spins in place, where a debugger can see it.
        .sect   ".vecs"
        .global dm_vectors
        .global dm_isr
        .align  1024
dm_vectors:
        .loop   15
        B       .S2     $
        NOP     5
        NOP
        NOP
        NOP
        NOP
        NOP
        NOP
        .endloop
        B       .S2     dm_isr
        NOP     5
        NOP
        NOP
        NOP
        NOP
        NOP
        NOP
