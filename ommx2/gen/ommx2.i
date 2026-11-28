; Copyright © 2026 Ruben Aparicio (@raparici)
; SPDX-License-Identifier: MPL-2.0
;
; OMMX2: vasm macros, one guest source for both boards (generated from the ISA table).

OMMX2_SZ_B   equ 0
OMMX2_SZ_W   equ 1
OMMX2_SZ_L   equ 2
OMMX2_SZ_Q   equ 3
V0           equ 0
V1           equ 1
V2           equ 2
V3           equ 3
V4           equ 4
V5           equ 5
V6           equ 6
V7           equ 7
V8           equ 8
V9           equ 9
V10          equ 10
V11          equ 11
V12          equ 12
V13          equ 13
V14          equ 14
V15          equ 15
A0_IND       equ $10
A0_POST      equ $18
A0_PRE       equ $20
A0_D16       equ $28
A1_IND       equ $11
A1_POST      equ $19
A1_PRE       equ $21
A1_D16       equ $29
A2_IND       equ $12
A2_POST      equ $1A
A2_PRE       equ $22
A2_D16       equ $2A
A3_IND       equ $13
A3_POST      equ $1B
A3_PRE       equ $23
A3_D16       equ $2B
A4_IND       equ $14
A4_POST      equ $1C
A4_PRE       equ $24
A4_D16       equ $2C
A5_IND       equ $15
A5_POST      equ $1D
A5_PRE       equ $25
A5_D16       equ $2D
A6_IND       equ $16
A6_POST      equ $1E
A6_PRE       equ $26
A6_D16       equ $2E
A7_IND       equ $17
A7_POST      equ $1F
A7_PRE       equ $27
A7_D16       equ $2F
PC_D16       equ $3A
ABS_W        equ $38
ABS_L        equ $39
IMM          equ $3C
IMMW         equ $3D
DN           equ $3E

OMMX2_OP     macro
             dc.w    $FC00|((\1)<<8)|((\2)<<6)|(\6)
             dc.w    ((\5)<<12)|((\4)<<8)|(\3)
             endm
OLOADD       macro
             OMMX2_OP 0,OMMX2_SZ_\0,$01,\1,\2,\3
             endm
OLOADQ       macro
             OMMX2_OP 1,OMMX2_SZ_\0,$01,\1,\2,\3
             endm
OSTORED      macro
             OMMX2_OP 0,OMMX2_SZ_\0,$02,\1,\2,\3
             endm
OSTOREQ      macro
             OMMX2_OP 1,OMMX2_SZ_\0,$02,\1,\2,\3
             endm
OSTOREMD     macro
             OMMX2_OP 0,OMMX2_SZ_\0,$03,\1,\2,\3
             endm
OSTOREMQ     macro
             OMMX2_OP 1,OMMX2_SZ_\0,$03,\1,\2,\3
             endm
OMOVED       macro
             OMMX2_OP 0,OMMX2_SZ_\0,$04,\1,\2,\3
             endm
OMOVEQ       macro
             OMMX2_OP 1,OMMX2_SZ_\0,$04,\1,\2,\3
             endm
ODUPD        macro
             OMMX2_OP 0,OMMX2_SZ_\0,$05,\1,\2,\3
             endm
ODUPQ        macro
             OMMX2_OP 1,OMMX2_SZ_\0,$05,\1,\2,\3
             endm
OINSD        macro
             OMMX2_OP 0,OMMX2_SZ_\0,$06,\1,\2,\3
             endm
OINSQ        macro
             OMMX2_OP 1,OMMX2_SZ_\0,$06,\1,\2,\3
             endm
OEXTD        macro
             OMMX2_OP 0,OMMX2_SZ_\0,$07,\1,\2,\3
             endm
OEXTQ        macro
             OMMX2_OP 1,OMMX2_SZ_\0,$07,\1,\2,\3
             endm
OEXTQD       macro
             OMMX2_OP 0,OMMX2_SZ_\0,$08,\1,\2,\3
             endm
OEXTQQ       macro
             OMMX2_OP 1,OMMX2_SZ_\0,$08,\1,\2,\3
             endm
OADDD        macro
             OMMX2_OP 0,OMMX2_SZ_\0,$10,\1,\2,\3
             endm
OADDQ        macro
             OMMX2_OP 1,OMMX2_SZ_\0,$10,\1,\2,\3
             endm
OSUBD        macro
             OMMX2_OP 0,OMMX2_SZ_\0,$11,\1,\2,\3
             endm
OSUBQ        macro
             OMMX2_OP 1,OMMX2_SZ_\0,$11,\1,\2,\3
             endm
OADDSD       macro
             OMMX2_OP 0,OMMX2_SZ_\0,$12,\1,\2,\3
             endm
OADDSQ       macro
             OMMX2_OP 1,OMMX2_SZ_\0,$12,\1,\2,\3
             endm
OSUBSD       macro
             OMMX2_OP 0,OMMX2_SZ_\0,$13,\1,\2,\3
             endm
OSUBSQ       macro
             OMMX2_OP 1,OMMX2_SZ_\0,$13,\1,\2,\3
             endm
OADDUD       macro
             OMMX2_OP 0,OMMX2_SZ_\0,$14,\1,\2,\3
             endm
OADDUQ       macro
             OMMX2_OP 1,OMMX2_SZ_\0,$14,\1,\2,\3
             endm
OSUBUD       macro
             OMMX2_OP 0,OMMX2_SZ_\0,$15,\1,\2,\3
             endm
OSUBUQ       macro
             OMMX2_OP 1,OMMX2_SZ_\0,$15,\1,\2,\3
             endm
OMULD        macro
             OMMX2_OP 0,OMMX2_SZ_\0,$16,\1,\2,\3
             endm
OMULQ        macro
             OMMX2_OP 1,OMMX2_SZ_\0,$16,\1,\2,\3
             endm
OMULHD       macro
             OMMX2_OP 0,OMMX2_SZ_\0,$17,\1,\2,\3
             endm
OMULHQ       macro
             OMMX2_OP 1,OMMX2_SZ_\0,$17,\1,\2,\3
             endm
OMUL88D      macro
             OMMX2_OP 0,OMMX2_SZ_\0,$18,\1,\2,\3
             endm
OMUL88Q      macro
             OMMX2_OP 1,OMMX2_SZ_\0,$18,\1,\2,\3
             endm
OMLAD        macro
             OMMX2_OP 0,OMMX2_SZ_\0,$19,\1,\2,\3
             endm
OMLAQ        macro
             OMMX2_OP 1,OMMX2_SZ_\0,$19,\1,\2,\3
             endm
OMLSD        macro
             OMMX2_OP 0,OMMX2_SZ_\0,$1A,\1,\2,\3
             endm
OMLSQ        macro
             OMMX2_OP 1,OMMX2_SZ_\0,$1A,\1,\2,\3
             endm
OMULLSQ      macro
             OMMX2_OP 1,OMMX2_SZ_\0,$1B,\1,\2,\3
             endm
OMULLUQ      macro
             OMMX2_OP 1,OMMX2_SZ_\0,$1C,\1,\2,\3
             endm
OQRDMULHD    macro
             OMMX2_OP 0,OMMX2_SZ_\0,$1D,\1,\2,\3
             endm
OQRDMULHQ    macro
             OMMX2_OP 1,OMMX2_SZ_\0,$1D,\1,\2,\3
             endm
OMINSD       macro
             OMMX2_OP 0,OMMX2_SZ_\0,$1E,\1,\2,\3
             endm
OMINSQ       macro
             OMMX2_OP 1,OMMX2_SZ_\0,$1E,\1,\2,\3
             endm
OMAXSD       macro
             OMMX2_OP 0,OMMX2_SZ_\0,$1F,\1,\2,\3
             endm
OMAXSQ       macro
             OMMX2_OP 1,OMMX2_SZ_\0,$1F,\1,\2,\3
             endm
OMINUD       macro
             OMMX2_OP 0,OMMX2_SZ_\0,$20,\1,\2,\3
             endm
OMINUQ       macro
             OMMX2_OP 1,OMMX2_SZ_\0,$20,\1,\2,\3
             endm
OMAXUD       macro
             OMMX2_OP 0,OMMX2_SZ_\0,$21,\1,\2,\3
             endm
OMAXUQ       macro
             OMMX2_OP 1,OMMX2_SZ_\0,$21,\1,\2,\3
             endm
OABDSD       macro
             OMMX2_OP 0,OMMX2_SZ_\0,$22,\1,\2,\3
             endm
OABDSQ       macro
             OMMX2_OP 1,OMMX2_SZ_\0,$22,\1,\2,\3
             endm
OABDUD       macro
             OMMX2_OP 0,OMMX2_SZ_\0,$23,\1,\2,\3
             endm
OABDUQ       macro
             OMMX2_OP 1,OMMX2_SZ_\0,$23,\1,\2,\3
             endm
OAVGSD       macro
             OMMX2_OP 0,OMMX2_SZ_\0,$24,\1,\2,\3
             endm
OAVGSQ       macro
             OMMX2_OP 1,OMMX2_SZ_\0,$24,\1,\2,\3
             endm
OAVGUD       macro
             OMMX2_OP 0,OMMX2_SZ_\0,$25,\1,\2,\3
             endm
OAVGUQ       macro
             OMMX2_OP 1,OMMX2_SZ_\0,$25,\1,\2,\3
             endm
OCMPEQD      macro
             OMMX2_OP 0,OMMX2_SZ_\0,$26,\1,\2,\3
             endm
OCMPEQQ      macro
             OMMX2_OP 1,OMMX2_SZ_\0,$26,\1,\2,\3
             endm
OCMPGTD      macro
             OMMX2_OP 0,OMMX2_SZ_\0,$27,\1,\2,\3
             endm
OCMPGTQ      macro
             OMMX2_OP 1,OMMX2_SZ_\0,$27,\1,\2,\3
             endm
OCMPGED      macro
             OMMX2_OP 0,OMMX2_SZ_\0,$28,\1,\2,\3
             endm
OCMPGEQ      macro
             OMMX2_OP 1,OMMX2_SZ_\0,$28,\1,\2,\3
             endm
OCMPHID      macro
             OMMX2_OP 0,OMMX2_SZ_\0,$29,\1,\2,\3
             endm
OCMPHIQ      macro
             OMMX2_OP 1,OMMX2_SZ_\0,$29,\1,\2,\3
             endm
OCMPHSD      macro
             OMMX2_OP 0,OMMX2_SZ_\0,$2A,\1,\2,\3
             endm
OCMPHSQ      macro
             OMMX2_OP 1,OMMX2_SZ_\0,$2A,\1,\2,\3
             endm
OANDD        macro
             OMMX2_OP 0,OMMX2_SZ_\0,$2B,\1,\2,\3
             endm
OANDQ        macro
             OMMX2_OP 1,OMMX2_SZ_\0,$2B,\1,\2,\3
             endm
OORD         macro
             OMMX2_OP 0,OMMX2_SZ_\0,$2C,\1,\2,\3
             endm
OORQ         macro
             OMMX2_OP 1,OMMX2_SZ_\0,$2C,\1,\2,\3
             endm
OEORD        macro
             OMMX2_OP 0,OMMX2_SZ_\0,$2D,\1,\2,\3
             endm
OEORQ        macro
             OMMX2_OP 1,OMMX2_SZ_\0,$2D,\1,\2,\3
             endm
OANDND       macro
             OMMX2_OP 0,OMMX2_SZ_\0,$2E,\1,\2,\3
             endm
OANDNQ       macro
             OMMX2_OP 1,OMMX2_SZ_\0,$2E,\1,\2,\3
             endm
OBSLD        macro
             OMMX2_OP 0,OMMX2_SZ_\0,$2F,\1,\2,\3
             endm
OBSLQ        macro
             OMMX2_OP 1,OMMX2_SZ_\0,$2F,\1,\2,\3
             endm
OSLLD        macro
             OMMX2_OP 0,OMMX2_SZ_\0,$30,\1,\2,\3
             endm
OSLLQ        macro
             OMMX2_OP 1,OMMX2_SZ_\0,$30,\1,\2,\3
             endm
OSRLD        macro
             OMMX2_OP 0,OMMX2_SZ_\0,$31,\1,\2,\3
             endm
OSRLQ        macro
             OMMX2_OP 1,OMMX2_SZ_\0,$31,\1,\2,\3
             endm
OSRAD        macro
             OMMX2_OP 0,OMMX2_SZ_\0,$32,\1,\2,\3
             endm
OSRAQ        macro
             OMMX2_OP 1,OMMX2_SZ_\0,$32,\1,\2,\3
             endm
OSRARD       macro
             OMMX2_OP 0,OMMX2_SZ_\0,$33,\1,\2,\3
             endm
OSRARQ       macro
             OMMX2_OP 1,OMMX2_SZ_\0,$33,\1,\2,\3
             endm
OPADDD       macro
             OMMX2_OP 0,OMMX2_SZ_\0,$34,\1,\2,\3
             endm
OPADDQ       macro
             OMMX2_OP 1,OMMX2_SZ_\0,$34,\1,\2,\3
             endm
OPACKSD      macro
             OMMX2_OP 0,OMMX2_SZ_\0,$35,\1,\2,\3
             endm
OPACKSQ      macro
             OMMX2_OP 1,OMMX2_SZ_\0,$35,\1,\2,\3
             endm
OPACKUD      macro
             OMMX2_OP 0,OMMX2_SZ_\0,$36,\1,\2,\3
             endm
OPACKUQ      macro
             OMMX2_OP 1,OMMX2_SZ_\0,$36,\1,\2,\3
             endm
OUNPKSLD     macro
             OMMX2_OP 0,OMMX2_SZ_\0,$37,\1,\2,\3
             endm
OUNPKSLQ     macro
             OMMX2_OP 1,OMMX2_SZ_\0,$37,\1,\2,\3
             endm
OUNPKSHD     macro
             OMMX2_OP 0,OMMX2_SZ_\0,$38,\1,\2,\3
             endm
OUNPKSHQ     macro
             OMMX2_OP 1,OMMX2_SZ_\0,$38,\1,\2,\3
             endm
OUNPKULD     macro
             OMMX2_OP 0,OMMX2_SZ_\0,$39,\1,\2,\3
             endm
OUNPKULQ     macro
             OMMX2_OP 1,OMMX2_SZ_\0,$39,\1,\2,\3
             endm
OUNPKUHD     macro
             OMMX2_OP 0,OMMX2_SZ_\0,$3A,\1,\2,\3
             endm
OUNPKUHQ     macro
             OMMX2_OP 1,OMMX2_SZ_\0,$3A,\1,\2,\3
             endm
OZIPLD       macro
             OMMX2_OP 0,OMMX2_SZ_\0,$3B,\1,\2,\3
             endm
OZIPLQ       macro
             OMMX2_OP 1,OMMX2_SZ_\0,$3B,\1,\2,\3
             endm
OZIPHD       macro
             OMMX2_OP 0,OMMX2_SZ_\0,$3C,\1,\2,\3
             endm
OZIPHQ       macro
             OMMX2_OP 1,OMMX2_SZ_\0,$3C,\1,\2,\3
             endm
OUZPLD       macro
             OMMX2_OP 0,OMMX2_SZ_\0,$3D,\1,\2,\3
             endm
OUZPLQ       macro
             OMMX2_OP 1,OMMX2_SZ_\0,$3D,\1,\2,\3
             endm
OUZPHD       macro
             OMMX2_OP 0,OMMX2_SZ_\0,$3E,\1,\2,\3
             endm
OUZPHQ       macro
             OMMX2_OP 1,OMMX2_SZ_\0,$3E,\1,\2,\3
             endm
OTRNLD       macro
             OMMX2_OP 0,OMMX2_SZ_\0,$3F,\1,\2,\3
             endm
OTRNLQ       macro
             OMMX2_OP 1,OMMX2_SZ_\0,$3F,\1,\2,\3
             endm
OTRNHD       macro
             OMMX2_OP 0,OMMX2_SZ_\0,$40,\1,\2,\3
             endm
OTRNHQ       macro
             OMMX2_OP 1,OMMX2_SZ_\0,$40,\1,\2,\3
             endm
OREV16D      macro
             OMMX2_OP 0,OMMX2_SZ_\0,$41,\1,\2,\3
             endm
OREV16Q      macro
             OMMX2_OP 1,OMMX2_SZ_\0,$41,\1,\2,\3
             endm
OREV32D      macro
             OMMX2_OP 0,OMMX2_SZ_\0,$42,\1,\2,\3
             endm
OREV32Q      macro
             OMMX2_OP 1,OMMX2_SZ_\0,$42,\1,\2,\3
             endm
OREV64D      macro
             OMMX2_OP 0,OMMX2_SZ_\0,$43,\1,\2,\3
             endm
OREV64Q      macro
             OMMX2_OP 1,OMMX2_SZ_\0,$43,\1,\2,\3
             endm
OTBLD        macro
             OMMX2_OP 0,OMMX2_SZ_\0,$44,\1,\2,\3
             endm
OTBLQ        macro
             OMMX2_OP 1,OMMX2_SZ_\0,$44,\1,\2,\3
             endm
OPERMD       macro
             OMMX2_OP 0,OMMX2_SZ_\0,$45,\1,\2,\3
             endm
OMINTD       macro
             OMMX2_OP 0,OMMX2_SZ_\0,$46,\1,\2,\3
             endm
OMINTQ       macro
             OMMX2_OP 1,OMMX2_SZ_\0,$46,\1,\2,\3
             endm
OC2PD        macro
             OMMX2_OP 0,OMMX2_SZ_\0,$47,\1,\2,\3
             endm
OC2PQ        macro
             OMMX2_OP 1,OMMX2_SZ_\0,$47,\1,\2,\3
             endm
OFADDD       macro
             OMMX2_OP 0,OMMX2_SZ_\0,$60,\1,\2,\3
             endm
OFADDQ       macro
             OMMX2_OP 1,OMMX2_SZ_\0,$60,\1,\2,\3
             endm
OFSUBD       macro
             OMMX2_OP 0,OMMX2_SZ_\0,$61,\1,\2,\3
             endm
OFSUBQ       macro
             OMMX2_OP 1,OMMX2_SZ_\0,$61,\1,\2,\3
             endm
OFMULD       macro
             OMMX2_OP 0,OMMX2_SZ_\0,$62,\1,\2,\3
             endm
OFMULQ       macro
             OMMX2_OP 1,OMMX2_SZ_\0,$62,\1,\2,\3
             endm
OFMLAD       macro
             OMMX2_OP 0,OMMX2_SZ_\0,$63,\1,\2,\3
             endm
OFMLAQ       macro
             OMMX2_OP 1,OMMX2_SZ_\0,$63,\1,\2,\3
             endm
OFMLSD       macro
             OMMX2_OP 0,OMMX2_SZ_\0,$64,\1,\2,\3
             endm
OFMLSQ       macro
             OMMX2_OP 1,OMMX2_SZ_\0,$64,\1,\2,\3
             endm
OFMIND       macro
             OMMX2_OP 0,OMMX2_SZ_\0,$65,\1,\2,\3
             endm
OFMINQ       macro
             OMMX2_OP 1,OMMX2_SZ_\0,$65,\1,\2,\3
             endm
OFMAXD       macro
             OMMX2_OP 0,OMMX2_SZ_\0,$66,\1,\2,\3
             endm
OFMAXQ       macro
             OMMX2_OP 1,OMMX2_SZ_\0,$66,\1,\2,\3
             endm
OFABSD       macro
             OMMX2_OP 0,OMMX2_SZ_\0,$67,\1,\2,\3
             endm
OFABSQ       macro
             OMMX2_OP 1,OMMX2_SZ_\0,$67,\1,\2,\3
             endm
OFNEGD       macro
             OMMX2_OP 0,OMMX2_SZ_\0,$68,\1,\2,\3
             endm
OFNEGQ       macro
             OMMX2_OP 1,OMMX2_SZ_\0,$68,\1,\2,\3
             endm
OFCMPEQD     macro
             OMMX2_OP 0,OMMX2_SZ_\0,$69,\1,\2,\3
             endm
OFCMPEQQ     macro
             OMMX2_OP 1,OMMX2_SZ_\0,$69,\1,\2,\3
             endm
OFCMPGTD     macro
             OMMX2_OP 0,OMMX2_SZ_\0,$6A,\1,\2,\3
             endm
OFCMPGTQ     macro
             OMMX2_OP 1,OMMX2_SZ_\0,$6A,\1,\2,\3
             endm
OFCMPGED     macro
             OMMX2_OP 0,OMMX2_SZ_\0,$6B,\1,\2,\3
             endm
OFCMPGEQ     macro
             OMMX2_OP 1,OMMX2_SZ_\0,$6B,\1,\2,\3
             endm
OFRECPED     macro
             OMMX2_OP 0,OMMX2_SZ_\0,$6C,\1,\2,\3
             endm
OFRECPEQ     macro
             OMMX2_OP 1,OMMX2_SZ_\0,$6C,\1,\2,\3
             endm
OFRECPSD     macro
             OMMX2_OP 0,OMMX2_SZ_\0,$6D,\1,\2,\3
             endm
OFRECPSQ     macro
             OMMX2_OP 1,OMMX2_SZ_\0,$6D,\1,\2,\3
             endm
OFRSQRTED    macro
             OMMX2_OP 0,OMMX2_SZ_\0,$6E,\1,\2,\3
             endm
OFRSQRTEQ    macro
             OMMX2_OP 1,OMMX2_SZ_\0,$6E,\1,\2,\3
             endm
OFRSQRTSD    macro
             OMMX2_OP 0,OMMX2_SZ_\0,$6F,\1,\2,\3
             endm
OFRSQRTSQ    macro
             OMMX2_OP 1,OMMX2_SZ_\0,$6F,\1,\2,\3
             endm
OFCVTFSD     macro
             OMMX2_OP 0,OMMX2_SZ_\0,$70,\1,\2,\3
             endm
OFCVTFSQ     macro
             OMMX2_OP 1,OMMX2_SZ_\0,$70,\1,\2,\3
             endm
OFCVTSFD     macro
             OMMX2_OP 0,OMMX2_SZ_\0,$71,\1,\2,\3
             endm
OFCVTSFQ     macro
             OMMX2_OP 1,OMMX2_SZ_\0,$71,\1,\2,\3
             endm
OFDIVD       macro
             OMMX2_OP 0,OMMX2_SZ_\0,$72,\1,\2,\3
             endm
OFDIVQ       macro
             OMMX2_OP 1,OMMX2_SZ_\0,$72,\1,\2,\3
             endm
OFSQRTD      macro
             OMMX2_OP 0,OMMX2_SZ_\0,$73,\1,\2,\3
             endm
OFSQRTQ      macro
             OMMX2_OP 1,OMMX2_SZ_\0,$73,\1,\2,\3
             endm
OFDOTD       macro
             OMMX2_OP 0,OMMX2_SZ_\0,$74,\1,\2,\3
             endm
OFDOTQ       macro
             OMMX2_OP 1,OMMX2_SZ_\0,$74,\1,\2,\3
             endm
OFPADDD      macro
             OMMX2_OP 0,OMMX2_SZ_\0,$75,\1,\2,\3
             endm
OFPADDQ      macro
             OMMX2_OP 1,OMMX2_SZ_\0,$75,\1,\2,\3
             endm
OFPMIND      macro
             OMMX2_OP 0,OMMX2_SZ_\0,$76,\1,\2,\3
             endm
OFPMINQ      macro
             OMMX2_OP 1,OMMX2_SZ_\0,$76,\1,\2,\3
             endm
OFPMAXD      macro
             OMMX2_OP 0,OMMX2_SZ_\0,$77,\1,\2,\3
             endm
OFPMAXQ      macro
             OMMX2_OP 1,OMMX2_SZ_\0,$77,\1,\2,\3
             endm
OFFMAD       macro
             OMMX2_OP 0,OMMX2_SZ_\0,$80,\1,\2,\3
             endm
OFFMAQ       macro
             OMMX2_OP 1,OMMX2_SZ_\0,$80,\1,\2,\3
             endm
OFFMSD       macro
             OMMX2_OP 0,OMMX2_SZ_\0,$81,\1,\2,\3
             endm
OFFMSQ       macro
             OMMX2_OP 1,OMMX2_SZ_\0,$81,\1,\2,\3
             endm
OFCVTHD      macro
             OMMX2_OP 0,OMMX2_SZ_\0,$82,\1,\2,\3
             endm
OFCVTHQ      macro
             OMMX2_OP 1,OMMX2_SZ_\0,$82,\1,\2,\3
             endm
OFCVTHND     macro
             OMMX2_OP 0,OMMX2_SZ_\0,$83,\1,\2,\3
             endm
OFCVTHNQ     macro
             OMMX2_OP 1,OMMX2_SZ_\0,$83,\1,\2,\3
             endm
OSDOTD       macro
             OMMX2_OP 0,OMMX2_SZ_\0,$84,\1,\2,\3
             endm
OSDOTQ       macro
             OMMX2_OP 1,OMMX2_SZ_\0,$84,\1,\2,\3
             endm
OUDOTD       macro
             OMMX2_OP 0,OMMX2_SZ_\0,$85,\1,\2,\3
             endm
OUDOTQ       macro
             OMMX2_OP 1,OMMX2_SZ_\0,$85,\1,\2,\3
             endm
OAESEQ       macro
             OMMX2_OP 1,OMMX2_SZ_\0,$86,\1,\2,\3
             endm
OAESDQ       macro
             OMMX2_OP 1,OMMX2_SZ_\0,$87,\1,\2,\3
             endm

; system ops
OIDENT       macro               ; OIDENT Dn  (\1 = n)
             dc.w    $FC00|(\1),$00E0
             endm
ONCALL       macro               ; ONCALL #id
             dc.w    $FD3C,$00E1,\1
             endm
OQUERY       macro               ; OQUERY Dn  (leaf in, value out)
             dc.w    $FC00|(\1),$00E2
             endm
OSAVE        macro               ; OSAVE vea  (memory modes only; extension words appended by the caller)
             dc.w    $FC00|(\1),$00E3
             endm
ORESTORE     macro
             dc.w    $FC00|(\1),$00E4
             endm
