/* SPDX-License-Identifier: GPL-2.0-only
 * wddm4: the private escape shared by the miniport (DxgkDdiEscape) and the user-mode caller
 * (D3DKMTEscape, D3DKMT_ESCAPE_DRIVERPRIVATE). One operation: resubmit the verified draw
 * stream with the fragment shader's four constant-colour immediates chosen by the caller,
 * and return the 16x16 destination exactly as the CPU reads it afterwards.
 * Fixed-width fields only; the layout is the same for the ARM64 kernel and user builds.
 */
#ifndef Q2Q_WDDM4_ESCAPE_H
#define Q2Q_WDDM4_ESCAPE_H

#define Q2Q_WDDM4_MAGIC 0x34515132U /* "2QQ4" */
#define Q2Q_WDDM4_VERSION 1U
#define Q2Q_WDDM4_OP_DRAW 1U
#define Q2Q_WDDM4_PIXELS 256U
/* IEEE half floats; only 0.0 .. 1.0 (0x0000 .. 0x3c00) is accepted. */
#define Q2Q_WDDM4_HALF_ONE 0x3c00U

typedef struct _Q2Q_WDDM4_ESCAPE {
    /* in */
    unsigned int Magic;
    unsigned int Version;
    unsigned int Size;
    unsigned int Op;
    unsigned int Sequence;
    unsigned short Colour[4]; /* R, G, B, A as half floats */
    /* out */
    int EngineStatus;          /* NTSTATUS of the submission itself */
    int FenceWaitStatus;       /* NTSTATUS of the wait on the event the DPC signals */
    unsigned int Gate;         /* bit0 mapped, bit1 GMU/OOB gate, bit2 CB0 association */
    unsigned int WptrBefore;
    unsigned int WptrPublished;
    unsigned int RptrBefore;
    unsigned int RbbmBefore;
    unsigned int Token;
    unsigned int Fence;
    unsigned int ShadowRptr;
    unsigned int Rptr;
    unsigned int Wptr;
    unsigned int Fault;
    unsigned int CpInterrupt;
    unsigned int RbbmAfter;
    unsigned int MaskReadback;
    unsigned int MaskAfter;
    unsigned int IsrCalls;
    unsigned int IsrFenceCalls;
    unsigned int IsrOrStatus;
    unsigned int IsrQueuedDpc;
    unsigned int DpcSignals;
    unsigned int Watchdog;
    unsigned int ElapsedUs;
    unsigned int Submissions;  /* completed submissions of this engine including this one */
    unsigned int Pixels[Q2Q_WDDM4_PIXELS];
} Q2Q_WDDM4_ESCAPE;

#endif
