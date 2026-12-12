; FORMAT.COM V0.1 - CP/M 2.2, Intel 8080 ASM
; B only. Directory initialization, not physical format.
        ORG     100H
        LXI     SP,STKTOP
        LXI     D,BANNER
        CALL    PRINT
; Require exactly B: with optional surrounding spaces.
        LXI     H,80H
        MOV     B,M
        INX     H
        CALL    SKIP
        MOV     A,B
        CPI     2
        JC      USAGE
        MOV     A,M
        ANI     0DFH
        CPI     'B'
        JNZ     USAGE
        INX     H
        DCR     B
        MOV     A,M
        CPI     ':'
        JNZ     USAGE
        INX     H
        DCR     B
        CALL    SKIP
        MOV     A,B
        ORA     A
        JNZ     USAGE
; Page zero JP WBOOT, operand points at BIOS+3.
        LDA     0
        CPI     0C3H
        JNZ     BADGEO
        LHLD    1
        DCX     H
        DCX     H
        DCX     H
        SHLD    BIOS
        CALL    SELB
        MOV     A,H
        ORA     L
        JZ      BADGEO
        MOV     E,M
        INX     H
        MOV     D,M
        XCHG
        SHLD    XLT
        MOV     A,H
        ORA     L
        JZ      BADGEO
; Validate the complete translation table.
        LXI     D,EXXLT
        MVI     B,26
        CALL    MATCH
        JNZ     BADGEO
        CALL    SELB
        MOV     A,H
        ORA     L
        JZ      BADGEO
        LXI     D,10
        DAD     D
        MOV     E,M
        INX     H
        MOV     D,M
        XCHG
        MOV     A,H
        ORA     L
        JZ      BADGEO
        LXI     D,EXDPB
        MVI     B,15
        CALL    MATCH
        JNZ     BADGEO
        XRA     A
        STA     SECNO
        STA     CNT5
        STA     CNTF
        STA     CNTO
SCAN:   CALL    READS
        JNZ     RDERR
        LXI     H,BUF
        MVI     B,4
SCENT:  MOV     A,M
        PUSH    H
        LXI     H,CNT5
        CPI     0E5H
        JZ      SCINC
        LXI     H,CNTF
        CPI     0FFH
        JZ      SCINC
        LXI     H,CNTO
SCINC:  INR     M
        POP     H
        LXI     D,32
        DAD     D
        DCR     B
        JNZ     SCENT
        CALL    NEXT
        JNZ     SCAN
        LXI     D,INFO
        CALL    PRINT
        LXI     D,ME5
        CALL    PRINT
        LDA     CNT5
        CALL    DECOUT
        LXI     D,MFF
        CALL    PRINT
        LDA     CNTF
        CALL    DECOUT
        LXI     D,MOTH
        CALL    PRINT
        LDA     CNTO
        CALL    DECOUT
        LXI     D,ASK
        CALL    PRINT
        MVI     C,1
        CALL    5
        ANI     0DFH
        CPI     'Y'
        JNZ     CANCEL
        LXI     D,WRMSG
        CALL    PRINT
        XRA     A
        STA     SECNO
WRLOOP: LXI     H,BUF
        MVI     B,128
FILL:   MVI     M,0E5H
        INX     H
        DCR     B
        JNZ     FILL
        CALL    SETUP
        JNZ     BADGEO
        MVI     C,1     ; directory write
        MVI     A,42    ; BIOS WRITE
        CALL    BCALL
        ORA     A
        JNZ     WRERR
        CALL    NEXT
        JNZ     WRLOOP
        LXI     D,VRMSG
        CALL    PRINT
        XRA     A
        STA     SECNO
VRLOOP: CALL    READS
        JNZ     RDERR
        LXI     H,BUF
        MVI     B,128
VBYTE:  MOV     A,M
        CPI     0E5H
        JNZ     VRERR
        INX     H
        DCR     B
        JNZ     VBYTE
        CALL    NEXT
        JNZ     VRLOOP
        LXI     D,OKMSG
        JMP     FINISH
USAGE:  LXI     D,USEMSG
        JMP     FINISH
BADGEO: LXI     D,GEOERR
        JMP     FINISH
RDERR:  LXI     D,RDMSG
        JMP     FINISH
WRERR:  LXI     D,WERR
        JMP     FINISH
VRERR:  LXI     D,VERR
        JMP     FINISH
CANCEL: LXI     D,CANMSG
FINISH: CALL    PRINT
        MVI     C,13    ; reset disk system
        CALL    5
        JMP     0
; Skip spaces within command tail (B=count, HL=pointer).
SKIP:   MOV     A,B
        ORA     A
        RZ
        MOV     A,M
        CPI     20H
        RNZ
        INX     H
        DCR     B
        JMP     SKIP
; Compare B bytes at HL and DE. Z on match.
MATCH:  LDAX    D
        CMP     M
        RNZ
        INX     D
        INX     H
        DCR     B
        JNZ     MATCH
        RET
; BIOS call: A=jump table byte offset, BC/DE arguments.
; PCHL tail dispatch: BIOS RET returns to original caller.
BCALL:  PUSH    D
        MOV     E,A
        MVI     D,0
        LHLD    BIOS
        DAD     D
        POP     D
        PCHL
SELB:   LXI     B,1     ; C=drive B, E=0 (first select)
        LXI     D,0
        MVI     A,27
        JMP     BCALL
; Re-select B before EVERY transfer. Track 2, logical 0..15.
SETUP:  CALL    SELB
        MOV     A,H
        ORA     L
        JZ      SETBAD
        LXI     B,2
        MVI     A,30    ; SETTRK
        CALL    BCALL
        LDA     SECNO
        CPI     16
        JNC     SETBAD
        MOV     C,A
        MVI     B,0
        LHLD    XLT
        XCHG
        MVI     A,48    ; SECTRAN
        CALL    BCALL
        MOV     A,H
        ORA     A
        JNZ     SETBAD
        MOV     A,L
        ORA     A
        JZ      SETBAD
        CPI     27
        JNC     SETBAD
        MOV     B,H
        MOV     C,L
        MVI     A,33    ; SETSEC
        CALL    BCALL
        LXI     B,BUF
        MVI     A,36    ; SETDMA
        CALL    BCALL
        XRA     A
        RET
SETBAD: MVI     A,1
        ORA     A
        RET
READS:  CALL    SETUP
        RNZ
        MVI     A,39    ; READ
        CALL    BCALL
        ORA     A
        RET
NEXT:   LDA     SECNO
        INR     A
        STA     SECNO
        CPI     16
        RET
PRINT:  MVI     C,9
        JMP     5
; Decimal 0..64. Preserve remainder across BDOS output.
DECOUT: MVI     B,'0'
DEC10:  CPI     10
        JC      DEC1
        SUI     10
        INR     B
        JMP     DEC10
DEC1:   PUSH    PSW
        MOV     A,B
        CPI     '0'
        JZ      DECON
        MOV     E,A
        MVI     C,2
        CALL    5
DECON:  POP     PSW
        ADI     '0'
        MOV     E,A
        MVI     C,2
        JMP     5
EXDPB:  DB      26,0,3,7,0,242,0,63,0,0C0H,0,16,0,2,0
EXXLT:  DB      1,7,13,19,25,5,11,17,23,3,9,15,21
        DB      2,8,14,20,26,6,12,18,24,4,10,16,22
BANNER: DB      13,10,'CP/M Directory Formatter V0.1',13,10,'$'
INFO:   DB      'Drive B: 64 entries, 16 sectors',13,10
        DB      'Before format:',13,10,'$'
ME5:    DB      'E5 entries: $'
MFF:    DB      13,10,'FF entries: $'
MOTH:   DB      13,10,'Other     : $'
ASK:    DB      13,10,'Format drive B: (Y/N)? $'
WRMSG:  DB      13,10,'Formatting directory...',13,10,'$'
VRMSG:  DB      'Verifying directory...',13,10,'$'
OKMSG:  DB      'FORMAT: PASS',13,10,'$'
USEMSG: DB      'Usage: FORMAT B:',13,10,'$'
GEOERR: DB      'ERROR: BIOS/geometry mismatch',13,10,'$'
RDMSG:  DB      'ERROR: directory read',13,10,'$'
WERR:   DB      'ERROR: directory write',13,10,'$'
VERR:   DB      'ERROR: verify mismatch',13,10,'$'
CANMSG: DB      13,10,'Cancelled',13,10,'$'
BIOS:   DW      0
XLT:    DW      0
SECNO:  DB      0
CNT5:   DB      0
CNTF:   DB      0
CNTO:   DB      0
BUF:    DS      128
        DS      128
STKTOP  EQU     $
        END
