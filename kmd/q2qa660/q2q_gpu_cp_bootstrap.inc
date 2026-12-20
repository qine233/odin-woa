/* SPDX-License-Identifier: GPL-2.0-only
 * Three ordered publications: ME_INIT, original CP_SET_SECURE_MODE 0, then the work,
 * with the a6xx_start TSB 64-bit address mode programmed before SQE start.
 * Full rendering, optional LLCC/HWCG/preemption and IRQ delivery are not enabled.
 */
#include "q2q_cp_init_contract.h"
#define Q2Q_CP_TOKEN 0x660c0004U
#define Q2Q_CP_FENCE 0x660cf001U
#define Q2Q_CP_IB_DWORD 256U
#define Q2Q_CP_IB_DWORDS 684U
#define Q2Q_EV_CACHE_INVALIDATE 49U
#define Q2Q_HLSQ_INVALIDATE 0x000fffffU
#define Q2Q_EV_TIMESTAMP 0x40000000U
#define Q2Q_SEQ_COUNT 4U
#define Q2Q_EV_SETUP_CCU_FLUSH_COLOR 29U
#define Q2Q_EV_SETUP_CCU_FLUSH_DEPTH 28U
#define Q2Q_EV_CACHE_CLEAN 4U
#define Q2Q_EV_POST_CCU_FLUSH_COLOR 29U
#define Q2Q_SEQ0_VALUE 0x660c1001U
#define Q2Q_SEQ1_VALUE 0x660c1002U
#define Q2Q_SEQ2_VALUE 0x660c1003U
#define Q2Q_SEQ3_VALUE 0x660c1004U
static const ULONG Q2qSeqDwords[Q2Q_SEQ_COUNT]={48,64,80,96};
#define Q2Q_DRAW_VS_BYTE 768U
#define Q2Q_DRAW_FS_BYTE 896U
#define Q2Q_DRAW_VB_BYTE 4032U
#define Q2Q_DRAW_DATA_COUNT 18U
static const ULONG Q2qDrawData[Q2Q_DRAW_DATA_COUNT][2]={{193,0x03000000U},{224,0x00003c00U},{225,0x20488000U},{227,0x20488001U},{228,0x00003804U},{229,0x20488002U},{230,0x00003c00U},{231,0x20488003U},{233,0x03000000U},{1008,0xbf800000U},{1009,0xbf800000U},{1011,0x3f800000U},{1012,0x3f800000U},{1013,0xbf800000U},{1015,0x3f800000U},{1016,0xbf800000U},{1017,0x3f800000U},{1019,0x3f800000U}};
/* Interrupt service: the original a6xx handler order, status read then written to the
 * clear command. Counters only; nothing else is touched. Masks everything on a storm. */
static volatile LONG Q2qIsrCalls,Q2qIsrFenceCalls,Q2qIsrEmpty;
static volatile ULONG Q2qIsrFirst,Q2qIsrOr;
static BOOLEAN q2q_gfx_isr_body(VOID)
{
    ULONG pending;
    LONG calls;
    if (!RunGfx) return FALSE;
    pending=READ_REGISTER_ULONG((volatile ULONG *)(RunGfx+0x201*4));
    WRITE_REGISTER_ULONG((volatile ULONG *)(RunGfx+0x37*4),pending);
    calls=InterlockedIncrement(&Q2qIsrCalls);
    if (calls==1) Q2qIsrFirst=pending;
    Q2qIsrOr|=pending;
    if (!pending) InterlockedIncrement(&Q2qIsrEmpty);
    if (pending&0x00100000U) InterlockedIncrement(&Q2qIsrFenceCalls);
    if (calls>=16) WRITE_REGISTER_ULONG((volatile ULONG *)(RunGfx+0x38*4),0);
    return TRUE;
}
static ULONG Q2qCanaryCount,Q2qCanaryFirst,Q2qCanaryLast;
#define Q2Q_SNAP_COUNT 16U
static const ULONG Q2qSnapDwords[Q2Q_SNAP_COUNT]={112,113,114,115,116,117,118,119,120,121,122,123,124,125,126,127};
#define Q2Q_TSB_COUNT 5U
static const ULONG Q2qTsbIndices[Q2Q_TSB_COUNT]={0xf800,0xf801,0xf802,0xf803,0xf810};
#define Q2Q_SQE_STAT_COUNT 0x33U
#define Q2Q_2D_MARKER_BLIT 12U
#define Q2Q_2D_PIXELS 256U
#define Q2Q_2D_DST_DWORD (Q2Q_2D_DST_BYTE/4U)
#define Q2Q_EV_CCU_INVALIDATE_COLOR 25U
#define Q2Q_EV_CCU_INVALIDATE_DEPTH 24U
#define Q2Q_EV_LABEL 63U
#define Q2Q_2D_CCU_CNTL 0x18000000U
#define Q2Q_2D_DBG_ECO_BLIT 0x04100000U
#define Q2Q_2D_BLIT_OP_SCALE 3U
#define Q2Q_2D_DST_BYTE 2048U
#define Q2Q_2D_DST_PITCH 64U
#define Q2Q_2D_DST_BR 0x000f000fU
#define Q2Q_2D_BLIT_CNTL 0x10f03080U
#define Q2Q_2D_DST_FORMAT 0x0000f180U
#define Q2Q_2D_DST_INFO 0x00000030U
#define Q2Q_2D_COUNT 14U
static const ULONG Q2qTwoDIndices[Q2Q_2D_COUNT]={0x8405,0x8406,0x8c2c,0x8c2d,0x8c2e,0x8c2f,0x8c00,0x8400,0xacc0,0x8c01,0x8c17,0x8c18,0x8c19,0x8c1a};
#define Q2Q_CP_SCRATCH_INDEX 0x883U
#define Q2Q_CP_SCRATCH 0x660ce4a1U
#define Q2Q_CP_SENTINEL 0x660bad00U
static BOOLEAN CpExecAttempted;

static NTSTATUS cp_read(ULONG index,ULONG *value)
{
    if (!value || index>=0x10000 || !gpu_gx_live_gate()) return STATUS_DEVICE_NOT_READY;
    *value=READ_REGISTER_ULONG((volatile ULONG *)(RunGfx+index*4));
    return gpu_gx_live_gate()?STATUS_SUCCESS:STATUS_DEVICE_NOT_READY;
}

static NTSTATUS cp_write_checked(ULONG index,ULONG value)
{
    ULONG actual=0;
    NTSTATUS status;
    if (index>=0x10000 || !gpu_gx_live_gate()) return STATUS_DEVICE_NOT_READY;
    WRITE_REGISTER_ULONG((volatile ULONG *)(RunGfx+index*4),value);
    _DataSynchronizationBarrier();
    status=cp_read(index,&actual);
    if (!NT_SUCCESS(status)) return status;
    if (actual!=value) {
        trace_val("cp_exec_write_mismatch_index",STATUS_DEVICE_PROTOCOL_ERROR,index);
        trace_val("cp_exec_write_mismatch_actual",STATUS_DEVICE_PROTOCOL_ERROR,actual);
        return STATUS_DEVICE_PROTOCOL_ERROR;
    }
    return STATUS_SUCCESS;
}

#include "q2q_cp_fifo_gate.inc"

static ULONG cp_packet(ULONG opcode,ULONG count)
{
    ULONG x=opcode,y=count,po=1,pc=1;
    while (x) { po^=x&1U;x>>=1; }
    while (y) { pc^=y&1U;y>>=1; }
    return 0x70000000U|(po<<23)|(opcode<<16)|(pc<<15)|count;
}

static ULONG cp_packet4(ULONG index,ULONG count)
{
    /* cp_type4_packet from the audited source: CP_TYPE4_PKT | count |
     * odd_parity(count)<<7 | (index & 0x3FFFF)<<8 | odd_parity(index)<<27. */
    ULONG x=index,y=count,pi=1,pc=1;
    while (x) { pi^=x&1U;x>>=1; }
    while (y) { pc^=y&1U;y>>=1; }
    return 0x40000000U|count|(pc<<7)|((index&0x3FFFFU)<<8)|(pi<<27);
}

static NTSTATUS gpu_cp_prepare(VOID)
{
    volatile ULONG *result;
    ULONG *ring,*list,*ib;
    ULONG value=0,i,token=0,rptr=0,wptr=0,shadow=0,fault=0,irq=0,fence=0;
    ULONG fenceTs=0,irqFirst=0,scratch=0,TwoDAfter[Q2Q_2D_COUNT]={0};
    ULONGLONG TwoDTarget=0;
    ULONG blitFirst=0,blitSame=0,blitUntouched=0,SeqAfter[Q2Q_SEQ_COUNT]={0};
    ULONG SnapAfter[Q2Q_SNAP_COUNT]={0},TsbAfter[Q2Q_TSB_COUNT]={0};
    ULONG phase,phaseDone=0,PhaseRptr[3]={0},PhaseWptr[3]={0},PhaseElapsed[3]={0},PhaseRbbm[3]={0};
    ULONG rbbmNow=0,cpIntMid=0,cpIntEnd=0,protectEnd=0,status1End=0,rbbmEnd=0;
    ULONG sqeStatRead=0,sqeStat=0,endReads=0;
    ULONG SqeStat[Q2Q_SQE_STAT_COUNT]={0},sqeStatCount=0,status1Mid=0;
    static const ULONG split_phases[3]={12,14,18};
    ULONG irqInfo[4]={0},irqMask=0,irqMaskAfter=0;
    NTSTATUS irqConnect=STATUS_UNSUCCESSFUL;
    ULONGLONG start,now,elapsed=0;
    NTSTATUS status,logged;
    ULONG fifoValues[4]={0},fifoProbes=0;
    ULONGLONG fifoElapsed=0;
    static const ULONG initial_zero[]={0x38,0x201,0x800,0x801,0x804,0x805,0x806,0x807,0x830,0x831,0x808,0x821,0xae};
    if (CpExecAttempted || !gpu_gx_live_gate()) return STATUS_INVALID_DEVICE_STATE;
    status=gpu_cp_buffers_after_activation();
    if (!NT_SUCCESS(status)) return status;
    status=gpu_sqe_content_check();
    if (!NT_SUCCESS(status)) return status;
    for (i=0;i<sizeof(initial_zero)/sizeof(initial_zero[0]);++i) {
        status=cp_read(initial_zero[i],&value);
        if (!NT_SUCCESS(status)) return status;
        if (value) {
            trace_val("cp_exec_initial_nonzero_index",STATUS_DEVICE_PROTOCOL_ERROR,initial_zero[i]);
            trace_val("cp_exec_initial_nonzero_value",STATUS_DEVICE_PROTOCOL_ERROR,value);
            return STATUS_DEVICE_PROTOCOL_ERROR;
        }
    }
    ring=CpCpus[0];result=CpCpus[1];list=CpCpus[2];
    result[0]=0;result[16]=Q2Q_CP_SENTINEL;result[32]=Q2Q_CP_SENTINEL;
    _DataSynchronizationBarrier();
    if (result[0]!=0 || result[16]!=Q2Q_CP_SENTINEL || result[32]!=Q2Q_CP_SENTINEL)
        return STATUS_DEVICE_PROTOCOL_ERROR;
    status=trace_val("cp_exec_attempted",STATUS_SUCCESS,1);
    if (!NT_SUCCESS(status)) return status;
    CpExecAttempted=TRUE;
    /* q2q cold-start order: configure before publishing SQE/ring and unhalt1.
     * The native BSP stop2 belongs to its stop path, not this prerequisite.
     * Initial0 is not called halted; unused bases/pointers and owned BOs are gated. */
    for (i=0;i<Q2Q_CP_SETUP_COUNT;++i) {
        status=cp_stage_setup(CpSetup[i][0],CpSetup[i][1]);
        if (!NT_SUCCESS(status)) return status;
    }
    /* a6xx_start writes this with the eleven ADDR_MODE_CNTL registers above; the
     * init contract carried those and not this one. Value 1, exact readback. */
    status=cp_write_checked(0xf810,1);
    if (!NT_SUCCESS(status)) return status;
    /* Match q2q's deassert sequence. ACK is observed, not required to fall:
     * neither q2q nor the audited source establishes that deassert contract. */
    if (CpUnhaltAttempted) return STATUS_INVALID_DEVICE_STATE;
    CpUnhaltAttempted=TRUE;
    status=cp_write_checked(0x3c45,0);
    if (NT_SUCCESS(status)) status=cp_write_checked(0x16,0);
    if (!NT_SUCCESS(status)) return status;
    status=cp_read(0x3c46,&value);
    if (NT_SUCCESS(status)) status=trace_val("cp_exec_gbif_ack_after_deassert_raw",STATUS_SUCCESS,value);
    if (!NT_SUCCESS(status)) return status;
    RtlZeroMemory(list,4096);
    for (i=0;i<Q2Q_CP_POWERUP_COUNT;++i) {
        list[4+i*2]=CpPowerupIndices[i];
        status=cp_read(CpPowerupIndices[i],&list[5+i*2]);
        if (!NT_SUCCESS(status)) return status;
    }
    list[3]=Q2Q_CP_LIST_LENGTH|(Q2Q_CP_LIST_OFFSET<<16);
    ring[0]=cp_packet(0x48,11);ring[1]=0x16f;ring[2]=3;ring[3]=0x20000000;
    ring[4]=ring[5]=ring[6]=0;ring[7]=2;
    ring[8]=(ULONG)CpIovas[2];ring[9]=(ULONG)(CpIovas[2]>>32);ring[10]=ring[11]=0;
    /* The same two audited packets, fetched INDIRECTLY. They are built in the
     * register-list BO at DWORD Q2Q_CP_IB_DWORD, far past the register list, and the
     * ring carries only cp_mem_packet(CP_INDIRECT_BUFFER_PFE,2,1) pointing at them. */
    ib=list+Q2Q_CP_IB_DWORD;
    TwoDTarget=CpIovas[1]+Q2Q_2D_DST_BYTE;
    /* The head of fd6_emit_restore for A6XX: CP_SET_MODE 0, fd6_cache_inv, the full
     * HLSQ_INVALIDATE_CMD and a wait, before anything else in the stream. */
    ib[0]=cp_packet(0x63,1);
    ib[1]=0;
    ib[2]=cp_packet(0x46,1);
    ib[3]=Q2Q_EV_CCU_INVALIDATE_COLOR;
    ib[4]=cp_packet(0x46,1);
    ib[5]=Q2Q_EV_CCU_INVALIDATE_DEPTH;
    ib[6]=cp_packet(0x46,1);
    ib[7]=Q2Q_EV_CACHE_INVALIDATE;
    ib[8]=cp_packet4(0xbb08,1);
    ib[9]=Q2Q_HLSQ_INVALIDATE;
    ib[10]=cp_packet(0x26,0);
    /* fd6_emit_restore block-config registers (RB/SP/TPL1/HLSQ/VPC/GRAS/UCHE DBG_ECO and chicken bits, through SP_MODE_CONTROL and PC_MODE_CNTL). */
    ib[11]=cp_packet4(0x8e04,1);
    ib[12]=0x04100000U;
    ib[13]=cp_packet4(0xae04,1);
    ib[14]=0x00000008U;
    ib[15]=cp_packet4(0xae00,1);
    ib[16]=0x01000000U;
    ib[17]=cp_packet4(0xae0f,1);
    ib[18]=0x0000003fU;
    ib[19]=cp_packet4(0xb605,1);
    ib[20]=0x00000044U;
    ib[21]=cp_packet4(0xb600,1);
    ib[22]=0x05008000U;
    ib[23]=cp_packet4(0xbe00,1);
    ib[24]=0x00000080U;
    ib[25]=cp_packet4(0xbe01,1);
    ib[26]=0x00000000U;
    ib[27]=cp_packet4(0x9600,1);
    ib[28]=0x02000000U;
    ib[29]=cp_packet4(0x8600,1);
    ib[30]=0x00000000U;
    ib[31]=cp_packet4(0xbe04,1);
    ib[32]=0x00000000U;
    ib[33]=cp_packet4(0xae03,1);
    ib[34]=0x00001400U;
    ib[35]=cp_packet4(0xab20,1);
    ib[36]=0x00000000U;
    ib[37]=cp_packet4(0xb182,1);
    ib[38]=0x00000000U;
    ib[39]=cp_packet4(0xbb11,1);
    ib[40]=0x00000000U;
    ib[41]=cp_packet4(0xe12,1);
    ib[42]=0x00000001U;
    ib[43]=cp_packet4(0xe19,1);
    ib[44]=0x00000084U;
    ib[45]=cp_packet4(0x8e01,1);
    ib[46]=0x00000000U;
    ib[47]=cp_packet4(0xa9a8,1);
    ib[48]=0x00000000U;
    ib[49]=cp_packet4(0xab00,1);
    ib[50]=0x00000005U;
    ib[51]=cp_packet4(0x9804,1);
    ib[52]=0x0000001fU;
    /* Rest of fd6_emit_restore after PC_MODE_CNTL, from the pinned Mesa reference stream. */
    ib[53]=cp_packet4(0xa009,1);
    ib[54]=0x00000001U;
    ib[55]=cp_packet4(0x9107,1);
    ib[56]=0x00000000U;
    ib[57]=cp_packet4(0x8811,1);
    ib[58]=0x00000010U;
    ib[59]=cp_packet4(0x8101,1);
    ib[60]=0x00000000U;
    ib[61]=cp_packet4(0x8109,1);
    ib[62]=0x00000000U;
    ib[63]=cp_packet4(0x8110,1);
    ib[64]=0x00000002U;
    ib[65]=cp_packet4(0x8818,1);
    ib[66]=0x00000000U;
    ib[67]=cp_packet4(0x8819,1);
    ib[68]=0x00000000U;
    ib[69]=cp_packet4(0x881a,1);
    ib[70]=0x00000000U;
    ib[71]=cp_packet4(0x881b,1);
    ib[72]=0x00000000U;
    ib[73]=cp_packet4(0x881c,1);
    ib[74]=0x00000000U;
    ib[75]=cp_packet4(0x881d,1);
    ib[76]=0x00000000U;
    ib[77]=cp_packet4(0x881e,1);
    ib[78]=0x00000000U;
    ib[79]=cp_packet4(0x88f0,1);
    ib[80]=0x00000000U;
    ib[81]=cp_packet4(0x9236,1);
    ib[82]=0x00000000U;
    ib[83]=cp_packet4(0x9300,1);
    ib[84]=0x00000000U;
    ib[85]=cp_packet4(0x9306,1);
    ib[86]=0x00000001U;
    ib[87]=cp_packet4(0x9980,1);
    ib[88]=0x00000000U;
    ib[89]=cp_packet4(0x9b07,1);
    ib[90]=0x00000000U;
    ib[91]=cp_packet4(0xb183,1);
    ib[92]=0x00000000U;
    ib[93]=cp_packet4(0x8099,1);
    ib[94]=0x00000000U;
    ib[95]=cp_packet4(0x809b,1);
    ib[96]=0x00000000U;
    ib[97]=cp_packet4(0x80a0,1);
    ib[98]=0x00000002U;
    ib[99]=cp_packet4(0x80af,1);
    ib[100]=0x00000000U;
    ib[101]=cp_packet4(0x9210,1);
    ib[102]=0x00000000U;
    ib[103]=cp_packet4(0x9211,1);
    ib[104]=0x00000000U;
    ib[105]=cp_packet4(0x9602,1);
    ib[106]=0x00000000U;
    ib[107]=cp_packet4(0x9e72,1);
    ib[108]=0x00000000U;
    ib[109]=cp_packet4(0xb309,1);
    ib[110]=0x000000a2U;
    ib[111]=cp_packet4(0xb986,1);
    ib[112]=0x0000fcfcU;
    ib[113]=cp_packet(0x26,0);
    ib[114]=cp_packet4(0xa007,1);
    ib[115]=0x00000000U;
    ib[116]=cp_packet4(0xa008,1);
    ib[117]=0x00000000U;
    ib[118]=cp_packet(0x43,3);
    ib[119]=0x00040000U;
    ib[120]=0x00000000U;
    ib[121]=0x00000000U;
    ib[122]=cp_packet4(0x9305,1);
    ib[123]=0x00000000U;
    ib[124]=cp_packet4(0x8100,1);
    ib[125]=0x00000000U;
    ib[126]=cp_packet4(0x8898,1);
    ib[127]=0x00000000U;
    ib[128]=cp_packet4(0x8870,1);
    ib[129]=0x00000000U;
    ib[130]=cp_packet4(0x8094,1);
    ib[131]=0x00000000U;
    ib[132]=cp_packet4(0x8100,1);
    ib[133]=0x00000000U;
    ib[134]=cp_packet4(0x8898,1);
    ib[135]=0x00000000U;
    ib[136]=cp_packet4(0xa012,1);
    ib[137]=0x00000000U;
    ib[138]=cp_packet4(0xa016,1);
    ib[139]=0x00000000U;
    ib[140]=cp_packet4(0xa01a,1);
    ib[141]=0x00000000U;
    ib[142]=cp_packet4(0xa01e,1);
    ib[143]=0x00000000U;
    ib[144]=cp_packet4(0xa022,1);
    ib[145]=0x00000000U;
    ib[146]=cp_packet4(0xa026,1);
    ib[147]=0x00000000U;
    ib[148]=cp_packet4(0xa02a,1);
    ib[149]=0x00000000U;
    ib[150]=cp_packet4(0xa02e,1);
    ib[151]=0x00000000U;
    ib[152]=cp_packet4(0xa032,1);
    ib[153]=0x00000000U;
    ib[154]=cp_packet4(0xa036,1);
    ib[155]=0x00000000U;
    ib[156]=cp_packet4(0xa03a,1);
    ib[157]=0x00000000U;
    ib[158]=cp_packet4(0xa03e,1);
    ib[159]=0x00000000U;
    ib[160]=cp_packet4(0xa042,1);
    ib[161]=0x00000000U;
    ib[162]=cp_packet4(0xa046,1);
    ib[163]=0x00000000U;
    ib[164]=cp_packet4(0xa04a,1);
    ib[165]=0x00000000U;
    ib[166]=cp_packet4(0xa04e,1);
    ib[167]=0x00000000U;
    ib[168]=cp_packet4(0xa052,1);
    ib[169]=0x00000000U;
    ib[170]=cp_packet4(0xa056,1);
    ib[171]=0x00000000U;
    ib[172]=cp_packet4(0xa05a,1);
    ib[173]=0x00000000U;
    ib[174]=cp_packet4(0xa05e,1);
    ib[175]=0x00000000U;
    ib[176]=cp_packet4(0xa062,1);
    ib[177]=0x00000000U;
    ib[178]=cp_packet4(0xa066,1);
    ib[179]=0x00000000U;
    ib[180]=cp_packet4(0xa06a,1);
    ib[181]=0x00000000U;
    ib[182]=cp_packet4(0xa06e,1);
    ib[183]=0x00000000U;
    ib[184]=cp_packet4(0xa072,1);
    ib[185]=0x00000000U;
    ib[186]=cp_packet4(0xa076,1);
    ib[187]=0x00000000U;
    ib[188]=cp_packet4(0xa07a,1);
    ib[189]=0x00000000U;
    ib[190]=cp_packet4(0xa07e,1);
    ib[191]=0x00000000U;
    ib[192]=cp_packet4(0xa082,1);
    ib[193]=0x00000000U;
    ib[194]=cp_packet4(0xa086,1);
    ib[195]=0x00000000U;
    ib[196]=cp_packet4(0xa08a,1);
    ib[197]=0x00000000U;
    ib[198]=cp_packet4(0xa08e,1);
    ib[199]=0x00000000U;
    ib[200]=cp_packet(0x46,1);
    ib[201]=0x00000026U;
    /* emit_setup with the A6XX event table: CCU flush (seqno) and invalidate, WFI, then the
     * GMEM RB_CCU_CNTL derived for a660v2 (1.5MiB GMEM). */
    ib[202]=cp_packet(0x46,4);
    ib[203]=Q2Q_EV_SETUP_CCU_FLUSH_COLOR|Q2Q_EV_TIMESTAMP;
    ib[204]=(ULONG)(CpIovas[1]+192);
    ib[205]=(ULONG)((CpIovas[1]+192)>>32);
    ib[206]=Q2Q_SEQ0_VALUE;
    ib[207]=cp_packet(0x46,4);
    ib[208]=Q2Q_EV_SETUP_CCU_FLUSH_DEPTH|Q2Q_EV_TIMESTAMP;
    ib[209]=(ULONG)(CpIovas[1]+256);
    ib[210]=(ULONG)((CpIovas[1]+256)>>32);
    ib[211]=Q2Q_SEQ1_VALUE;
    ib[212]=cp_packet(0x46,1);
    ib[213]=Q2Q_EV_CCU_INVALIDATE_COLOR;
    ib[214]=cp_packet(0x46,1);
    ib[215]=Q2Q_EV_CCU_INVALIDATE_DEPTH;
    ib[216]=cp_packet(0x26,0);
    ib[217]=cp_packet4(0x8e07,1);
    ib[218]=0xbec00000U;
    /* GMEM render target: no depth/stencil, RB_MRT[0] (pitch and array pitch in 64-byte units), MSAA off. */
    ib[219]=cp_packet4(0x8872,6);
    ib[220]=0x00000000U;
    ib[221]=0x00000000U;
    ib[222]=0x00000000U;
    ib[223]=0x00000000U;
    ib[224]=0x00000000U;
    ib[225]=0x00000000U;
    ib[226]=cp_packet4(0x8098,1);
    ib[227]=0x00000000U;
    ib[228]=cp_packet4(0x8881,1);
    ib[229]=0x00000000U;
    ib[230]=cp_packet4(0x8822,6);
    ib[231]=0x00000030U;
    ib[232]=0x00000001U;
    ib[233]=0x00000010U;
    ib[234]=(ULONG)TwoDTarget;
    ib[235]=(ULONG)(TwoDTarget>>32);
    ib[236]=0x00000000U;
    ib[237]=cp_packet4(0xa996,1);
    ib[238]=0x00000030U;
    ib[239]=cp_packet4(0x8903,3);
    ib[240]=0x00000000U;
    ib[241]=0x00000000U;
    ib[242]=0x00000000U;
    ib[243]=cp_packet4(0x8102,1);
    ib[244]=0x00000030U;
    ib[245]=cp_packet4(0x880f,1);
    ib[246]=0x00000000U;
    ib[247]=cp_packet4(0xa98a,1);
    ib[248]=0x00000000U;
    ib[249]=cp_packet4(0x8004,1);
    ib[250]=0x00000000U;
    ib[251]=cp_packet4(0xb300,2);
    ib[252]=0x00000000U;
    ib[253]=0x00000004U;
    ib[254]=cp_packet4(0x80a2,2);
    ib[255]=0x00000000U;
    ib[256]=0x00000004U;
    ib[257]=cp_packet4(0x8802,2);
    ib[258]=0x00000000U;
    ib[259]=0x00000004U;
    ib[260]=cp_packet4(0x88d5,1);
    ib[261]=0x00000000U;
    ib[262]=cp_packet4(0x9306,1);
    ib[263]=0x00000000U;
    /* Enter GMEM rendering mode; set bin/tile, window offset and scissor for one 16x16 tile. */
    ib[264]=cp_packet(0x65,1);
    ib[265]=4U;
    ib[266]=cp_packet4(0x80a1,1);
    ib[267]=0x03000103U;
    ib[268]=cp_packet4(0x8800,1);
    ib[269]=0x03000103U;
    ib[270]=cp_packet4(0x88d3,1);
    ib[271]=0x00000103U;
    /* RB_RENDER_CNTL, no flag buffers. */
    ib[272]=cp_packet4(0x8801,1);
    ib[273]=0x00000010U;
    ib[274]=cp_packet4(0x8890,1);
    ib[275]=0;
    ib[276]=cp_packet4(0x88d4,1);
    ib[277]=0;
    /* SP window offsets. */
    ib[278]=cp_packet4(0xb4d1,1);
    ib[279]=0x00000000U;
    ib[280]=cp_packet4(0xb307,1);
    ib[281]=0x00000000U;
    ib[282]=cp_packet4(0x80f0,2);
    ib[283]=0;
    ib[284]=0x000f000fU;
    /* GRAS_2D_RESOLVE_CNTL_1/2. */
    ib[285]=cp_packet4(0x840a,2);
    ib[286]=0x00000000U;
    ib[287]=0x000f000fU;
    /* Blit scissor for the same 16x16 tile; without it clear and resolve cover one 12x4 block. */
    ib[288]=cp_packet4(0x88d1,2);
    ib[289]=0;
    ib[290]=0x000f000fU;
    /* No binning pass: CP_SET_VISIBILITY_OVERRIDE 1, CP_SET_MODE 0. */
    ib[291]=cp_packet(0x64,1);
    ib[292]=0x00000001U;
    ib[293]=cp_packet(0x63,1);
    ib[294]=0x00000000U;
    /* GMEM fast clear: dst info, GMEM|CLEAR_MASK, base, 88D0, four clear colours, then BLIT event. */
    ib[295]=cp_packet(0x46,4);
    ib[296]=Q2Q_EV_CACHE_CLEAN|Q2Q_EV_TIMESTAMP;
    ib[297]=(ULONG)(CpIovas[1]+320);
    ib[298]=(ULONG)((CpIovas[1]+320)>>32);
    ib[299]=Q2Q_SEQ2_VALUE;
    ib[300]=cp_packet4(0x88d7,1);
    ib[301]=0x00001800U;
    ib[302]=cp_packet4(0x88e3,1);
    ib[303]=0x000000f2U;
    ib[304]=cp_packet4(0x88d6,1);
    ib[305]=0;
    ib[306]=cp_packet4(0x88d0,1);
    ib[307]=0;
    ib[308]=cp_packet4(0x88df,4);
    ib[309]=0x5a5a5a5aU;
    ib[310]=0x5a5a5a5aU;
    ib[311]=0x5a5a5a5aU;
    ib[312]=0x5a5a5a5aU;
    ib[313]=cp_packet(0x46,1);
    ib[314]=30U;
    /* RBBM_STATUS burst right after the GMEM clear BLIT event. */
    ib[315]=cp_packet(0x3e,3);
    ib[316]=0x210U;
    ib[317]=(ULONG)(CpIovas[1]+448);
    ib[318]=(ULONG)((CpIovas[1]+448)>>32);
    ib[319]=cp_packet(0x3e,3);
    ib[320]=0x210U;
    ib[321]=(ULONG)(CpIovas[1]+452);
    ib[322]=(ULONG)((CpIovas[1]+452)>>32);
    ib[323]=cp_packet(0x3e,3);
    ib[324]=0x210U;
    ib[325]=(ULONG)(CpIovas[1]+456);
    ib[326]=(ULONG)((CpIovas[1]+456)>>32);
    ib[327]=cp_packet(0x3e,3);
    ib[328]=0x210U;
    ib[329]=(ULONG)(CpIovas[1]+460);
    ib[330]=(ULONG)((CpIovas[1]+460)>>32);
    ib[331]=cp_packet(0x3e,3);
    ib[332]=0x210U;
    ib[333]=(ULONG)(CpIovas[1]+464);
    ib[334]=(ULONG)((CpIovas[1]+464)>>32);
    ib[335]=cp_packet(0x3e,3);
    ib[336]=0x210U;
    ib[337]=(ULONG)(CpIovas[1]+468);
    ib[338]=(ULONG)((CpIovas[1]+468)>>32);
    ib[339]=cp_packet(0x3e,3);
    ib[340]=0x210U;
    ib[341]=(ULONG)(CpIovas[1]+472);
    ib[342]=(ULONG)((CpIovas[1]+472)>>32);
    ib[343]=cp_packet(0x3e,3);
    ib[344]=0x210U;
    ib[345]=(ULONG)(CpIovas[1]+476);
    ib[346]=(ULONG)((CpIovas[1]+476)>>32);
    ib[347]=cp_packet(0x26,0);
    /* The draw: LRZ off, Mesa draw state written inline, shaders and vertices in this BO,
     * CP_DRAW_INDX_OFFSET TRILIST/AUTO_INDEX of 3 vertices, wait. */
    ib[348]=cp_packet4(0x8103,5);
    ib[349]=0x00000000U;
    ib[350]=0x00000000U;
    ib[351]=0x00000000U;
    ib[352]=0x00000000U;
    ib[353]=0x00000000U;
    ib[354]=cp_packet4(0xa00e,1);
    ib[355]=0x00000000U;
    ib[356]=cp_packet4(0xa00f,1);
    ib[357]=0x00000000U;
    ib[358]=cp_packet4(0x9803,1);
    ib[359]=0xffffffffU;
    ib[360]=cp_packet(0x26,0);
    ib[361]=cp_packet4(0x8887,1);
    ib[362]=0x00000000U;
    ib[363]=cp_packet4(0x8010,6);
    ib[364]=0x41000000U;
    ib[365]=0x41000000U;
    ib[366]=0x41000000U;
    ib[367]=0x41000000U;
    ib[368]=0x3f000000U;
    ib[369]=0x3f000000U;
    ib[370]=cp_packet4(0x80d0,2);
    ib[371]=0x00000000U;
    ib[372]=0x000f000fU;
    ib[373]=cp_packet4(0x8006,1);
    ib[374]=0x0007fdffU;
    ib[375]=cp_packet4(0xbb08,1);
    ib[376]=0x000000ffU;
    ib[377]=cp_packet4(0xb800,1);
    ib[378]=0x00000100U;
    ib[379]=cp_packet4(0xb801,1);
    ib[380]=0x00000000U;
    ib[381]=cp_packet4(0xb802,1);
    ib[382]=0x00000000U;
    ib[383]=cp_packet4(0xb803,1);
    ib[384]=0x00000000U;
    ib[385]=cp_packet4(0xbb10,1);
    ib[386]=0x00000100U;
    ib[387]=cp_packet4(0xa823,1);
    ib[388]=0x00000100U;
    ib[389]=cp_packet4(0xa83b,1);
    ib[390]=0x00000000U;
    ib[391]=cp_packet4(0xa863,1);
    ib[392]=0x00000000U;
    ib[393]=cp_packet4(0xa894,1);
    ib[394]=0x00000000U;
    ib[395]=cp_packet4(0xab04,1);
    ib[396]=0x00000100U;
    ib[397]=cp_packet4(0xab20,1);
    ib[398]=0x00000000U;
    ib[399]=cp_packet4(0xa800,1);
    ib[400]=0x00100080U;
    ib[401]=cp_packet4(0xa824,1);
    ib[402]=0x00000001U;
    ib[403]=cp_packet4(0xa81b,7);
    ib[404]=0x00000000U;
    ib[405]=(ULONG)(CpIovas[2]+Q2Q_DRAW_VS_BYTE);
    ib[406]=(ULONG)((CpIovas[2]+Q2Q_DRAW_VS_BYTE)>>32);
    ib[407]=0x00000000U;
    ib[408]=0x00000000U;
    ib[409]=0x00000000U;
    ib[410]=0x00000000U;
    ib[411]=cp_packet4(0xa825,1);
    ib[412]=0x00000000U;
    ib[413]=cp_packet(0x32,3);
    ib[414]=0x00620000U;
    ib[415]=(ULONG)(CpIovas[2]+Q2Q_DRAW_VS_BYTE);
    ib[416]=(ULONG)((CpIovas[2]+Q2Q_DRAW_VS_BYTE)>>32);
    ib[417]=cp_packet4(0xa980,1);
    ib[418]=0x85900080U;
    ib[419]=cp_packet4(0xab05,1);
    ib[420]=0x00000001U;
    ib[421]=cp_packet4(0xa982,7);
    ib[422]=0x00000000U;
    ib[423]=(ULONG)(CpIovas[2]+Q2Q_DRAW_FS_BYTE);
    ib[424]=(ULONG)((CpIovas[2]+Q2Q_DRAW_FS_BYTE)>>32);
    ib[425]=0x00000000U;
    ib[426]=0x00000000U;
    ib[427]=0x00000000U;
    ib[428]=0x00000000U;
    ib[429]=cp_packet4(0xa9a9,1);
    ib[430]=0x00000000U;
    ib[431]=cp_packet(0x34,3);
    ib[432]=0x00720000U;
    ib[433]=(ULONG)(CpIovas[2]+Q2Q_DRAW_FS_BYTE);
    ib[434]=(ULONG)((CpIovas[2]+Q2Q_DRAW_FS_BYTE)>>32);
    ib[435]=cp_packet4(0x9b07,1);
    ib[436]=0x00000000U;
    ib[437]=cp_packet4(0xa000,1);
    ib[438]=0x00000101U;
    ib[439]=cp_packet4(0xa0d0,1);
    ib[440]=0x0000000fU;
    ib[441]=cp_packet4(0xa001,6);
    ib[442]=0xfcfcfcfcU;
    ib[443]=0x0000fcfcU;
    ib[444]=0xfcfcfcfcU;
    ib[445]=0x000000fcU;
    ib[446]=0x0000fcfcU;
    ib[447]=0x00000000U;
    ib[448]=cp_packet4(0x9212,4);
    ib[449]=0xffffffffU;
    ib[450]=0xffffffffU;
    ib[451]=0xffffffffU;
    ib[452]=0xffffffffU;
    ib[453]=cp_packet4(0xa803,1);
    ib[454]=0x00000f00U;
    ib[455]=cp_packet4(0xa813,1);
    ib[456]=0x00000000U;
    ib[457]=cp_packet4(0x9301,1);
    ib[458]=0x00ff0004U;
    ib[459]=cp_packet4(0x9101,1);
    ib[460]=0x00ffff00U;
    ib[461]=cp_packet4(0x8001,1);
    ib[462]=0x00000000U;
    ib[463]=cp_packet4(0x9b01,1);
    ib[464]=0x00000004U;
    ib[465]=cp_packet4(0xa802,1);
    ib[466]=0x00000001U;
    ib[467]=cp_packet4(0x9104,1);
    ib[468]=0x0000ffffU;
    ib[469]=cp_packet4(0x809b,1);
    ib[470]=0x00000000U;
    ib[471]=cp_packet4(0x9806,1);
    ib[472]=0x00000000U;
    ib[473]=cp_packet4(0x9304,1);
    ib[474]=0xff00ff00U;
    ib[475]=cp_packet4(0xa99e,1);
    ib[476]=0x00000008U;
    ib[477]=cp_packet4(0xb982,5);
    ib[478]=0x00000007U;
    ib[479]=0xfcfcfcfcU;
    ib[480]=0xfcfcfcfcU;
    ib[481]=0xfcfcfcfcU;
    ib[482]=0x0000fcfcU;
    ib[483]=cp_packet4(0xb980,1);
    ib[484]=0x00000001U;
    ib[485]=cp_packet4(0x8005,1);
    ib[486]=0x00000000U;
    ib[487]=cp_packet4(0x8809,2);
    ib[488]=0x00000000U;
    ib[489]=0x00000000U;
    ib[490]=cp_packet4(0x8810,1);
    ib[491]=0x00000000U;
    ib[492]=cp_packet4(0x8101,1);
    ib[493]=0x00000000U;
    ib[494]=cp_packet4(0x8109,1);
    ib[495]=0x00000000U;
    ib[496]=cp_packet4(0xa98c,1);
    ib[497]=0xfcfcfc00U;
    ib[498]=cp_packet4(0xa98e,8);
    ib[499]=0x00000100U;
    ib[500]=0x00000100U;
    ib[501]=0x00000100U;
    ib[502]=0x00000100U;
    ib[503]=0x00000100U;
    ib[504]=0x00000100U;
    ib[505]=0x00000100U;
    ib[506]=0x00000100U;
    ib[507]=cp_packet4(0x9200,8);
    ib[508]=0x00000000U;
    ib[509]=0x00000000U;
    ib[510]=0x00000000U;
    ib[511]=0x00000000U;
    ib[512]=0x00000000U;
    ib[513]=0x00000000U;
    ib[514]=0x00000000U;
    ib[515]=0x00000000U;
    ib[516]=cp_packet4(0x9208,8);
    ib[517]=0x00000000U;
    ib[518]=0x00000000U;
    ib[519]=0x00000000U;
    ib[520]=0x00000000U;
    ib[521]=0x00000000U;
    ib[522]=0x00000000U;
    ib[523]=0x00000000U;
    ib[524]=0x00000000U;
    ib[525]=cp_packet4(0x880b,2);
    ib[526]=0x00000000U;
    ib[527]=0x00000001U;
    ib[528]=cp_packet4(0xa98d,1);
    ib[529]=0x00000001U;
    ib[530]=cp_packet4(0xa98b,1);
    ib[531]=0x0000000fU;
    ib[532]=cp_packet4(0x880d,1);
    ib[533]=0x0000000fU;
    ib[534]=cp_packet4(0x8100,1);
    ib[535]=0x00000000U;
    ib[536]=cp_packet4(0x8898,1);
    ib[537]=0x00000000U;
    ib[538]=cp_packet4(0x8870,1);
    ib[539]=0x00000001U;
    ib[540]=cp_packet4(0x8094,1);
    ib[541]=0x00000001U;
    ib[542]=cp_packet4(0xa090,2);
    ib[543]=0xc8200000U;
    ib[544]=0x00000001U;
    ib[545]=cp_packet4(0xa013,1);
    ib[546]=0x00000010U;
    ib[547]=cp_packet4(0xa010,3);
    ib[548]=(ULONG)(CpIovas[2]+Q2Q_DRAW_VB_BYTE);
    ib[549]=(ULONG)((CpIovas[2]+Q2Q_DRAW_VB_BYTE)>>32);
    ib[550]=0x00000030U;
    ib[551]=cp_packet4(0x8000,1);
    ib[552]=0x00000080U;
    ib[553]=cp_packet4(0x8090,1);
    ib[554]=0x00000014U;
    ib[555]=cp_packet4(0x8091,2);
    ib[556]=0x00100010U;
    ib[557]=0x00000010U;
    ib[558]=cp_packet4(0x8095,3);
    ib[559]=0x00000000U;
    ib[560]=0x00000000U;
    ib[561]=0x00000000U;
    ib[562]=cp_packet4(0x9b00,1);
    ib[563]=0x00000002U;
    ib[564]=cp_packet4(0x9108,1);
    ib[565]=0x00000003U;
    ib[566]=cp_packet4(0x9981,1);
    ib[567]=0x00000003U;
    ib[568]=cp_packet4(0x8a00,1);
    ib[569]=0x00000000U;
    ib[570]=cp_packet4(0x8a10,1);
    ib[571]=0x00000000U;
    ib[572]=cp_packet4(0x8a20,1);
    ib[573]=0x00000000U;
    ib[574]=cp_packet4(0x8a30,1);
    ib[575]=0x00000000U;
    ib[576]=cp_packet4(0x8864,1);
    ib[577]=0x00000000U;
    ib[578]=cp_packet4(0x8880,1);
    ib[579]=0x00000000U;
    ib[580]=cp_packet4(0x8871,1);
    ib[581]=0x00000000U;
    ib[582]=cp_packet4(0x8888,2);
    ib[583]=0x00000000U;
    ib[584]=0x00000000U;
    ib[585]=cp_packet4(0x8878,2);
    ib[586]=0x00000000U;
    ib[587]=0x00000000U;
    ib[588]=cp_packet4(0x8821,1);
    ib[589]=0x00000000U;
    ib[590]=cp_packet4(0x8820,1);
    ib[591]=0x000007e0U;
    ib[592]=cp_packet4(0x880e,1);
    ib[593]=0x00005555U;
    ib[594]=cp_packet4(0xa989,1);
    ib[595]=0x00000100U;
    ib[596]=cp_packet4(0x8865,1);
    ib[597]=0xffff0000U;
    ib[598]=cp_packet4(0x80b0,2);
    ib[599]=0x00000000U;
    ib[600]=0x000f000fU;
    ib[601]=cp_packet4(0x8860,4);
    ib[602]=0x00000000U;
    ib[603]=0x00000000U;
    ib[604]=0x00000000U;
    ib[605]=0x00000000U;
    ib[606]=cp_packet4(0x80a4,1);
    ib[607]=0x00000000U;
    ib[608]=cp_packet4(0x8804,1);
    ib[609]=0x00000000U;
    ib[610]=cp_packet4(0xb304,1);
    ib[611]=0x00000000U;
    ib[612]=cp_packet4(0x80a0,1);
    ib[613]=0x00000002U;
    ib[614]=cp_packet(0x26,0);
    ib[615]=cp_packet(0x38,3);
    ib[616]=0x00000184U;
    ib[617]=0x00000001U;
    ib[618]=0x00000003U;
    ib[619]=cp_packet(0x26,0);
    /* Resolve the GMEM tile to the system-memory destination surface. */
    ib[620]=cp_packet(0x65,1);
    ib[621]=6U;
    ib[622]=cp_packet4(0x88e3,1);
    ib[623]=0x00000000U;
    ib[624]=cp_packet4(0x88d7,1);
    ib[625]=0x00001800U;
    ib[626]=cp_packet4(0x88d8,2);
    ib[627]=(ULONG)TwoDTarget;
    ib[628]=(ULONG)(TwoDTarget>>32);
    ib[629]=cp_packet4(0x88da,1);
    ib[630]=(Q2Q_2D_DST_PITCH>>6);
    ib[631]=cp_packet4(0x88db,1);
    ib[632]=0x00000010U;
    ib[633]=cp_packet4(0x88d6,1);
    ib[634]=0;
    ib[635]=cp_packet(0x46,1);
    ib[636]=30U;
    /* RBBM_STATUS burst right after the resolve BLIT event. */
    ib[637]=cp_packet(0x3e,3);
    ib[638]=0x210U;
    ib[639]=(ULONG)(CpIovas[1]+480);
    ib[640]=(ULONG)((CpIovas[1]+480)>>32);
    ib[641]=cp_packet(0x3e,3);
    ib[642]=0x210U;
    ib[643]=(ULONG)(CpIovas[1]+484);
    ib[644]=(ULONG)((CpIovas[1]+484)>>32);
    ib[645]=cp_packet(0x3e,3);
    ib[646]=0x210U;
    ib[647]=(ULONG)(CpIovas[1]+488);
    ib[648]=(ULONG)((CpIovas[1]+488)>>32);
    ib[649]=cp_packet(0x3e,3);
    ib[650]=0x210U;
    ib[651]=(ULONG)(CpIovas[1]+492);
    ib[652]=(ULONG)((CpIovas[1]+492)>>32);
    ib[653]=cp_packet(0x3e,3);
    ib[654]=0x210U;
    ib[655]=(ULONG)(CpIovas[1]+496);
    ib[656]=(ULONG)((CpIovas[1]+496)>>32);
    ib[657]=cp_packet(0x3e,3);
    ib[658]=0x210U;
    ib[659]=(ULONG)(CpIovas[1]+500);
    ib[660]=(ULONG)((CpIovas[1]+500)>>32);
    ib[661]=cp_packet(0x3e,3);
    ib[662]=0x210U;
    ib[663]=(ULONG)(CpIovas[1]+504);
    ib[664]=(ULONG)((CpIovas[1]+504)>>32);
    ib[665]=cp_packet(0x3e,3);
    ib[666]=0x210U;
    ib[667]=(ULONG)(CpIovas[1]+508);
    ib[668]=(ULONG)((CpIovas[1]+508)>>32);
    /* Flush the colour CCU so the resolve reaches memory, then the verified token and fence. */
    ib[669]=cp_packet(0x46,4);
    ib[670]=Q2Q_EV_POST_CCU_FLUSH_COLOR|Q2Q_EV_TIMESTAMP;
    ib[671]=(ULONG)(CpIovas[1]+384);
    ib[672]=(ULONG)((CpIovas[1]+384)>>32);
    ib[673]=Q2Q_SEQ3_VALUE;
    ib[674]=cp_packet(0x26,0);
    ib[675]=cp_packet(0x3d,3);
    ib[676]=(ULONG)(CpIovas[1]+64);
    ib[677]=(ULONG)((CpIovas[1]+64)>>32);
    ib[678]=Q2Q_CP_TOKEN;
    ib[679]=cp_packet(0x46,4);
    ib[680]=0x4U|0x80000000U;
    ib[681]=(ULONG)(CpIovas[1]+128);
    ib[682]=(ULONG)((CpIovas[1]+128)>>32);
    ib[683]=Q2Q_CP_FENCE;
    /* Draw data in this BO, outside the register list and the indirect buffer: the
     * vertex shader, the fragment shader and three vec4 vertices of the reference. */
    for (i=0;i<Q2Q_DRAW_DATA_COUNT;++i) list[Q2qDrawData[i][0]]=Q2qDrawData[i][1];
    /* Original a6xx_rb_start order: CP_SET_SECURE_MODE 0 between ME_INIT and any work. */
    ring[12]=cp_packet(0x66,1);ring[13]=0;
    ring[14]=cp_packet(0x3f,3);
    ring[15]=(ULONG)(CpIovas[2]+Q2Q_CP_IB_DWORD*4);
    ring[16]=(ULONG)((CpIovas[2]+Q2Q_CP_IB_DWORD*4)>>32);
    ring[17]=Q2Q_CP_IB_DWORDS;
    _DataSynchronizationBarrier();
    for (i=0;i<18;++i) {
        status=trace_val("cp_exec_stream_dword",STATUS_SUCCESS,ring[i]);
        if (!NT_SUCCESS(status)) return status;
    }
    for (i=0;i<Q2Q_CP_IB_DWORDS;++i) {
        status=trace_val("cp_exec_ib_dword",STATUS_SUCCESS,ib[i]);
        if (!NT_SUCCESS(status)) return status;
    }
    for (i=0;i<Q2Q_DRAW_DATA_COUNT;++i) {
        status=trace_val("cp_exec_draw_data_dword",STATUS_SUCCESS,list[Q2qDrawData[i][0]]);
        if (!NT_SUCCESS(status)) return status;
    }
    status=trace_val("cp_exec_reglist_header",STATUS_SUCCESS,list[3]);
    if (!NT_SUCCESS(status)) return status;
    status=trace_val("cp_exec_result_before_token",STATUS_SUCCESS,result[16]);
    if (!NT_SUCCESS(status)) return status;
    status=trace_val("cp_exec_result_before_fence",STATUS_SUCCESS,result[32]);
    if (!NT_SUCCESS(status)) return status;
    /* Every 2D register is recorded before and after. A register that does not read
     * back is evidence for the blit trial, not a reason to fail this one, so only the
     * stream itself decides status. */
    for (i=0;i<Q2Q_2D_COUNT;++i) {
        status=cp_read(Q2qTwoDIndices[i],&scratch);
        if (!NT_SUCCESS(status)) return status;
        status=trace_val("cp_exec_2d_before_raw",STATUS_SUCCESS,scratch);
        if (!NT_SUCCESS(status)) return status;
    }
    /* The destination is part of the canary fill, so it must read the fill now. */
    for (i=0;i<Q2Q_2D_PIXELS;++i)
        if (result[Q2Q_2D_DST_DWORD+i]!=0xa5a5a5a5U) {
            trace_val("cp_exec_blit_dirty_before",STATUS_DEVICE_PROTOCOL_ERROR,
                      result[Q2Q_2D_DST_DWORD+i]);
            return STATUS_DEVICE_PROTOCOL_ERROR;
        }
    status=trace_val("cp_exec_blit_before_raw",STATUS_SUCCESS,result[Q2Q_2D_DST_DWORD]);
    if (!NT_SUCCESS(status)) return status;
    /* Each seqno slot is part of the canary fill and must read it now. */
    for (i=0;i<Q2Q_SEQ_COUNT;++i) {
        if (result[Q2qSeqDwords[i]]!=0xa5a5a5a5U) {
            trace_val("cp_exec_seqno_dirty_before",STATUS_DEVICE_PROTOCOL_ERROR,
                      result[Q2qSeqDwords[i]]);
            return STATUS_DEVICE_PROTOCOL_ERROR;
        }
        status=trace_val("cp_exec_seqno_before_raw",STATUS_SUCCESS,result[Q2qSeqDwords[i]]);
        if (!NT_SUCCESS(status)) return status;
    }
    for (i=0;i<Q2Q_SNAP_COUNT;++i) {
        if (result[Q2qSnapDwords[i]]!=0xa5a5a5a5U) {
            trace_val("cp_exec_snap_dirty_before",STATUS_DEVICE_PROTOCOL_ERROR,
                      result[Q2qSnapDwords[i]]);
            return STATUS_DEVICE_PROTOCOL_ERROR;
        }
    }
    /* The secure-video TSB registers the original a6xx_set_secvid programs: read
     * only, never written here. */
    for (i=0;i<Q2Q_TSB_COUNT;++i) {
        status=cp_read(Q2qTsbIndices[i],&scratch);
        if (!NT_SUCCESS(status)) return status;
        status=trace_val("cp_exec_tsb_before_raw",STATUS_SUCCESS,scratch);
        if (!NT_SUCCESS(status)) return status;
    }
    status=cp_write_checked(0x804,(ULONG)CpIovas[1]);
    if (NT_SUCCESS(status)) status=cp_write_checked(0x805,(ULONG)(CpIovas[1]>>32));
    if (NT_SUCCESS(status)) status=cp_write_checked(0x802,0x20c);
    if (NT_SUCCESS(status)) status=cp_write_checked(0x800,(ULONG)CpIovas[0]);
    if (NT_SUCCESS(status)) status=cp_write_checked(0x801,(ULONG)(CpIovas[0]>>32));
    if (NT_SUCCESS(status)) status=cp_write_checked(0x830,(ULONG)GpuSqeIova);
    if (NT_SUCCESS(status)) status=cp_write_checked(0x831,(ULONG)(GpuSqeIova>>32));
    if (!NT_SUCCESS(status)) return status;
    if (!gpu_gx_live_gate() || !NT_SUCCESS(gpu_sqe_content_check())) return STATUS_DEVICE_NOT_READY;
    fence=READ_REGISTER_ULONG((volatile ULONG *)(RunCont+0x2ec4c));
    if (fence&1U) return STATUS_DEVICE_NOT_READY;
    status=trace_val("cp_exec_owned_bases_verified_fifo_pending",STATUS_SUCCESS,16);
    if (!NT_SUCCESS(status)) return status;
    start=now_us(NULL);
    status=cp_write_checked(0x808,1);
    if (!NT_SUCCESS(status)) return status;
    status=cp_qualify_fifo(start,&fifoProbes,&fifoElapsed,fifoValues);
    if (!NT_SUCCESS(status)) {
        cp_report_fifo(status,fifoProbes,fifoElapsed,fifoValues);
        return status;
    }
    if (!gpu_gx_live_gate()) return STATUS_DEVICE_NOT_READY;
    now=now_us(NULL);
    if (now<start) return STATUS_DEVICE_PROTOCOL_ERROR;
    if (now-start>=100000U) return STATUS_IO_TIMEOUT;
    if (fifoProbes>=101) return STATUS_DEVICE_NOT_READY;
    /* Original a6xx order: ME_INIT retires and the GPU idles, then CP_SET_SECURE_MODE 0
     * retires and the GPU idles, then the work. One shared 101-sample/100ms budget and
     * the same drop gate per publication; nothing is logged inside the window. */
    /* Connect the translated GFX interrupt and unmask only the fence interrupt. A failed
     * connection is recorded and leaves the mask at 0; the stream runs either way. */
    Q2qIsrCalls=Q2qIsrFenceCalls=Q2qIsrEmpty=0;Q2qIsrFirst=Q2qIsrOr=0;
    irqConnect=q2q_irq_connect(irqInfo);
    if (NT_SUCCESS(irqConnect)) {
        WRITE_REGISTER_ULONG((volatile ULONG *)(RunGfx+0x38*4),0x00100000U);
        _DataSynchronizationBarrier();
        irqMask=READ_REGISTER_ULONG((volatile ULONG *)(RunGfx+0x38*4));
    }
    status=STATUS_IO_TIMEOUT;
    for (phase=0,i=fifoProbes;phase<3;++phase) {
    if (!gpu_gx_live_gate()) { status=STATUS_DEVICE_NOT_READY;break; }
    fence=READ_REGISTER_ULONG((volatile ULONG *)(RunCont+0x2ec4c));
    if (fence&1U) { status=STATUS_DEVICE_NOT_READY;break; }
    WRITE_REGISTER_ULONG((volatile ULONG *)(RunGfx+0x201c),split_phases[phase]);
    _DataSynchronizationBarrier();
    fence=READ_REGISTER_ULONG((volatile ULONG *)(RunCont+0x2ec4c));
    /* No retry of an uncertain WPTR. The normal source checks this same drop bit. */
    status=(fence&1U)?STATUS_DEVICE_NOT_READY:STATUS_IO_TIMEOUT;
    for (;i<101 && !(fence&1U);++i) {
        if (!gpu_gx_live_gate()) { status=STATUS_DEVICE_NOT_READY;break; }
        now=now_us(NULL);
        if (now<start) { status=STATUS_DEVICE_PROTOCOL_ERROR;break; }
        elapsed=now-start;
        if (elapsed>=100000U) break;
        _DataSynchronizationBarrier();
        token=result[16];shadow=result[0];fenceTs=result[32];
        if (!NT_SUCCESS(cp_read(0x806,&rptr)) || !NT_SUCCESS(cp_read(0x807,&wptr)) ||
                !NT_SUCCESS(cp_read(0x821,&fault)) || !NT_SUCCESS(cp_read(0x201,&irq))) {
            status=STATUS_DEVICE_NOT_READY;break;
        }
        now=now_us(NULL);
        if (now<start) { status=STATUS_DEVICE_PROTOCOL_ERROR;break; }
        elapsed=now-start;
        if (elapsed>=100000U) break;
        /* A hardware fault still fails. The interrupt status is recorded, not fatal:
         * this fence requests one, so requiring zero could never observe it. */
        if (irq && !irqFirst) irqFirst=irq;
        if (fault) { status=STATUS_DEVICE_PROTOCOL_ERROR;break; }
        if (phase<2 && !NT_SUCCESS(cp_read(0x210,&rbbmNow))) { status=STATUS_DEVICE_NOT_READY;break; }
        if (phase<2 ? (rptr==split_phases[phase] && wptr==split_phases[phase] &&
                       !(rbbmNow&0xfffffffeU))
                : (token==Q2Q_CP_TOKEN && fenceTs==Q2Q_CP_FENCE && shadow==18 &&
                   rptr==18 && wptr==18)) {
            status=STATUS_SUCCESS;break;
        }
        if (delay_one_ms(NULL)!=0) { status=STATUS_DEVICE_NOT_READY;break; }
    }
    PhaseRptr[phase]=rptr;PhaseWptr[phase]=wptr;PhaseElapsed[phase]=(ULONG)elapsed;
    PhaseRbbm[phase]=rbbmNow;phaseDone=phase+1;
    if (phase==1 && gpu_gx_live_gate()) (void)cp_read(0x823,&cpIntMid);
    if (phase==1 && gpu_gx_live_gate()) (void)cp_read(0x825,&status1Mid);
    if (!NT_SUCCESS(status)) break;
    }
    /* Give a delivered fence interrupt up to 20 ms, then mask and disconnect. */
    if (NT_SUCCESS(irqConnect)) {
        for (i=0;i<20 && NT_SUCCESS(status) && !Q2qIsrFenceCalls;++i)
            if (delay_one_ms(NULL)!=0) break;
        if (gpu_gx_live_gate()) {
            WRITE_REGISTER_ULONG((volatile ULONG *)(RunGfx+0x38*4),0);
            _DataSynchronizationBarrier();
            irqMaskAfter=READ_REGISTER_ULONG((volatile ULONG *)(RunGfx+0x38*4));
        }
        q2q_irq_disconnect();
    }
    /* The original snapshot read of the SQE state (CP_SQE_STAT 0..0x32: PC and registers),
     * taken while the SQE is still where a failed publication or an opcode error left it. */
    if (phaseDone && gpu_gx_live_gate() && (!NT_SUCCESS(status) || (cpIntMid&1U))) {
        for (i=0;i<Q2Q_SQE_STAT_COUNT;++i) {
            WRITE_REGISTER_ULONG((volatile ULONG *)(RunGfx+0x908*4),i);
            _DataSynchronizationBarrier();
            if (!NT_SUCCESS(cp_read(0x909,&SqeStat[i]))) break;
        }
        sqeStatCount=i;
    }
    /* Read-only decode of how the stream ended, whatever its outcome. The one write is
     * the original a6xx_cp_hw_err_callback selector SQE_STAT_ADDR=1, only on an opcode error. */
    if (gpu_gx_live_gate()) {
        if (NT_SUCCESS(cp_read(0x823,&cpIntEnd))) ++endReads;
        if (NT_SUCCESS(cp_read(0x824,&protectEnd))) ++endReads;
        if (NT_SUCCESS(cp_read(0x825,&status1End))) ++endReads;
        if (NT_SUCCESS(cp_read(0x210,&rbbmEnd))) ++endReads;
        if (endReads==4 && (cpIntEnd&1U)) {
            WRITE_REGISTER_ULONG((volatile ULONG *)(RunGfx+0x908*4),1);
            _DataSynchronizationBarrier();
            if (NT_SUCCESS(cp_read(0x909,&sqeStat))) sqeStatRead=1;
        }
        for (i=0;i<Q2Q_TSB_COUNT;++i) (void)cp_read(Q2qTsbIndices[i],&TsbAfter[i]);
    }
    if (NT_SUCCESS(status)) {
        for (i=0;i<Q2Q_2D_COUNT;++i) {
            NTSTATUS read=cp_read(Q2qTwoDIndices[i],&TwoDAfter[i]);
            if (!NT_SUCCESS(read)) { status=read;break; }
        }
    }
    /* Record the destination exactly as it reads: first pixel, how many of the pixels
     * equal it, and how many still hold the canary fill. The expected byte order is not
     * assumed here. */
    _DataSynchronizationBarrier();
    blitFirst=result[Q2Q_2D_DST_DWORD];
    for (i=0;i<Q2Q_2D_PIXELS;++i) {
        ULONG pixel=result[Q2Q_2D_DST_DWORD+i];
        if (pixel==blitFirst) ++blitSame;
        if (pixel==0xa5a5a5a5U) ++blitUntouched;
    }
    /* Every pixel still holding the fill means the blit did nothing: that is a failure,
     * and the counts are reported either way. */
    for (i=0;i<Q2Q_SEQ_COUNT;++i) SeqAfter[i]=result[Q2qSeqDwords[i]];
    for (i=0;i<Q2Q_SNAP_COUNT;++i) SnapAfter[i]=result[Q2qSnapDwords[i]];
    if (NT_SUCCESS(status) && blitUntouched==Q2Q_2D_PIXELS)
        status=STATUS_DEVICE_PROTOCOL_ERROR;
    if (NT_SUCCESS(status)) {
        for (i=0;i<4096;++i)
            if (!((i<4)||(i>=64&&i<68)||(i>=128&&i<132)||
                    (i>=192&&i<200)||(i>=256&&i<264)||(i>=320&&i<328)||(i>=384&&i<392)||
                    (i>=448&&i<512)||
                    (i>=Q2Q_2D_DST_BYTE&&i<Q2Q_2D_DST_BYTE+Q2Q_2D_PIXELS*4)) &&
                    ((volatile UCHAR *)result)[i]!=0xa5) {
                if (!Q2qCanaryCount) Q2qCanaryFirst=i;
                Q2qCanaryLast=i;++Q2qCanaryCount;
                status=STATUS_DEVICE_PROTOCOL_ERROR;
            }
        if (!gpu_gx_live_gate() || !NT_SUCCESS(gpu_sqe_content_check()))
            status=STATUS_DEVICE_NOT_READY;
    }
    logged=cp_report_fifo(STATUS_SUCCESS,fifoProbes,fifoElapsed,fifoValues);
    if (NT_SUCCESS(logged)) logged=trace_val("cp_exec_sqe_and_ring_config_verified",STATUS_SUCCESS,16);
    if (NT_SUCCESS(logged)) logged=trace_val("cp_exec_token_raw",status,token);
    if (NT_SUCCESS(logged)) logged=trace_val("cp_exec_shadow_rptr_raw",status,shadow);
    if (NT_SUCCESS(logged)) logged=trace_val("cp_exec_rptr_raw",status,rptr);
    if (NT_SUCCESS(logged)) logged=trace_val("cp_exec_wptr_raw",status,wptr);
    if (NT_SUCCESS(logged)) logged=trace_val("cp_exec_fault_raw",status,fault);
    if (NT_SUCCESS(logged)) logged=trace_val("cp_exec_irq_raw",status,irq);
    if (NT_SUCCESS(logged)) logged=trace_val("cp_exec_fenced_write_status_raw",status,fence);
    if (NT_SUCCESS(logged)) logged=trace_val("cp_exec_elapsed_us",status,elapsed);
    if (NT_SUCCESS(logged)) logged=trace_val("cp_exec_fence_ts_raw",status,fenceTs);
    if (NT_SUCCESS(logged)) logged=trace_val("cp_exec_irq_first_raw",status,irqFirst);
    for (i=0;i<Q2Q_2D_COUNT && NT_SUCCESS(logged);++i)
        logged=trace_val("cp_exec_2d_after_raw",status,TwoDAfter[i]);
    if (NT_SUCCESS(logged)) logged=trace_val("cp_exec_blit_first_raw",status,blitFirst);
    if (NT_SUCCESS(logged)) logged=trace_val("cp_exec_blit_same_count",status,blitSame);
    if (NT_SUCCESS(logged)) logged=trace_val("cp_exec_blit_untouched_count",status,blitUntouched);
    for (i=0;i<Q2Q_2D_PIXELS && NT_SUCCESS(logged);++i)
        logged=trace_val("cp_exec_pixel_raw",STATUS_SUCCESS,result[Q2Q_2D_DST_DWORD+i]);
    if (NT_SUCCESS(logged)) logged=trace_val("cp_exec_irq_connect_result",irqConnect,4);
    if (NT_SUCCESS(logged)) logged=trace_val("cp_exec_irq_vector",STATUS_SUCCESS,irqInfo[0]);
    if (NT_SUCCESS(logged)) logged=trace_val("cp_exec_irq_level",STATUS_SUCCESS,irqInfo[1]);
    if (NT_SUCCESS(logged)) logged=trace_val("cp_exec_irq_flags_share",STATUS_SUCCESS,irqInfo[2]);
    if (NT_SUCCESS(logged)) logged=trace_val("cp_exec_irq_affinity_low",STATUS_SUCCESS,irqInfo[3]);
    if (NT_SUCCESS(logged)) logged=trace_val("cp_exec_irq_mask_readback_raw",STATUS_SUCCESS,irqMask);
    if (NT_SUCCESS(logged)) logged=trace_val("cp_exec_irq_mask_after_raw",STATUS_SUCCESS,irqMaskAfter);
    if (NT_SUCCESS(logged)) logged=trace_val("cp_exec_isr_calls",STATUS_SUCCESS,(ULONG)Q2qIsrCalls);
    if (NT_SUCCESS(logged)) logged=trace_val("cp_exec_isr_fence_calls",STATUS_SUCCESS,(ULONG)Q2qIsrFenceCalls);
    if (NT_SUCCESS(logged)) logged=trace_val("cp_exec_isr_empty_calls",STATUS_SUCCESS,(ULONG)Q2qIsrEmpty);
    if (NT_SUCCESS(logged)) logged=trace_val("cp_exec_isr_first_status_raw",STATUS_SUCCESS,Q2qIsrFirst);
    if (NT_SUCCESS(logged)) logged=trace_val("cp_exec_isr_or_status_raw",STATUS_SUCCESS,Q2qIsrOr);
    if (NT_SUCCESS(logged)) logged=trace_val("cp_exec_isr_message",STATUS_SUCCESS,q2q_irq_message());
    if (NT_SUCCESS(logged)) logged=trace_val("cp_exec_isr_unarmed_calls",STATUS_SUCCESS,q2q_irq_unarmed());
    if (NT_SUCCESS(logged)) logged=trace_val("cp_exec_isr_watchdog_fired",STATUS_SUCCESS,q2q_irq_watchdog());
    if (NT_SUCCESS(logged)) logged=trace_val("cp_exec_canary_changed_bytes",STATUS_SUCCESS,Q2qCanaryCount);
    if (NT_SUCCESS(logged)) logged=trace_val("cp_exec_canary_first_offset",STATUS_SUCCESS,Q2qCanaryFirst);
    if (NT_SUCCESS(logged)) logged=trace_val("cp_exec_canary_last_offset",STATUS_SUCCESS,Q2qCanaryLast);
    if (NT_SUCCESS(logged)) logged=trace_val("cp_exec_canary_first_dword_raw",STATUS_SUCCESS,result[Q2qCanaryFirst/4U]);
    if (NT_SUCCESS(logged)) logged=trace_val("cp_exec_canary_last_dword_raw",STATUS_SUCCESS,result[Q2qCanaryLast/4U]);
    for (i=0;i<Q2Q_SEQ_COUNT && NT_SUCCESS(logged);++i)
        logged=trace_val("cp_exec_seqno_after_raw",status,SeqAfter[i]);
    for (i=0;i<Q2Q_SNAP_COUNT && NT_SUCCESS(logged);++i)
        logged=trace_val("cp_exec_snap_raw",STATUS_SUCCESS,SnapAfter[i]);
    if (NT_SUCCESS(logged)) logged=trace_val("cp_exec_phase_count",STATUS_SUCCESS,phaseDone);
    for (i=0;i<phaseDone && NT_SUCCESS(logged);++i) {
        logged=trace_val("cp_exec_phase_rptr_raw",STATUS_SUCCESS,PhaseRptr[i]);
        if (NT_SUCCESS(logged)) logged=trace_val("cp_exec_phase_wptr_raw",STATUS_SUCCESS,PhaseWptr[i]);
        if (NT_SUCCESS(logged)) logged=trace_val("cp_exec_phase_elapsed_us",STATUS_SUCCESS,PhaseElapsed[i]);
        if (NT_SUCCESS(logged)) logged=trace_val("cp_exec_phase_rbbm_status_raw",STATUS_SUCCESS,PhaseRbbm[i]);
    }
    if (NT_SUCCESS(logged)) logged=trace_val("cp_exec_mid_cp_interrupt_raw",STATUS_SUCCESS,cpIntMid);
    if (NT_SUCCESS(logged)) logged=trace_val("cp_exec_end_read_count",STATUS_SUCCESS,endReads);
    if (NT_SUCCESS(logged)) logged=trace_val("cp_exec_end_cp_interrupt_raw",STATUS_SUCCESS,cpIntEnd);
    if (NT_SUCCESS(logged)) logged=trace_val("cp_exec_end_protect_raw",STATUS_SUCCESS,protectEnd);
    if (NT_SUCCESS(logged)) logged=trace_val("cp_exec_end_status1_raw",STATUS_SUCCESS,status1End);
    if (NT_SUCCESS(logged)) logged=trace_val("cp_exec_end_rbbm_status_raw",STATUS_SUCCESS,rbbmEnd);
    if (NT_SUCCESS(logged)) logged=trace_val("cp_exec_sqe_stat_read",STATUS_SUCCESS,sqeStatRead);
    if (NT_SUCCESS(logged)) logged=trace_val("cp_exec_sqe_stat_opcode_raw",STATUS_SUCCESS,sqeStat);
    if (NT_SUCCESS(logged)) logged=trace_val("cp_exec_mid_status1_raw",STATUS_SUCCESS,status1Mid);
    if (NT_SUCCESS(logged)) logged=trace_val("cp_exec_sqe_stat_count",STATUS_SUCCESS,sqeStatCount);
    for (i=0;i<sqeStatCount && NT_SUCCESS(logged);++i)
        logged=trace_val("cp_exec_sqe_stat_raw",STATUS_SUCCESS,SqeStat[i]);
    for (i=0;i<Q2Q_TSB_COUNT && NT_SUCCESS(logged);++i)
        logged=trace_val("cp_exec_tsb_after_raw",STATUS_SUCCESS,TsbAfter[i]);
    if (NT_SUCCESS(logged)) logged=trace_val("cp_exec_2d_target_lo",status,(ULONG)TwoDTarget);
    if (NT_SUCCESS(logged)) logged=trace_val("cp_exec_memory_completion_result",status,16);
    return NT_SUCCESS(status)?logged:status;
}
