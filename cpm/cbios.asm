; RP2350 CBIOS Ver.0.1 -- CP/M 2.2, 64K
; Load at FA00H; disk offset 1680H; 6 physical sectors.
CCP EQU 0E400H
BDOS EQU 0EC06H
BIOS EQU 0FA00H
IOBYTE EQU 0003H
CDISK EQU 0004H
BDOSJP EQU 0005H
TBUFF EQU 0080H
NSECTS EQU 44
SPT EQU 26
CONSTA EQU 00H
CONDAT EQU 01H
PRTSTA EQU 02H
PRTDAT EQU 03H
AUXDAT EQU 05H
FDCD EQU 0AH
FDCT EQU 0BH
FDCS EQU 0CH
FDCOP EQU 0DH
FDCST EQU 0EH
DMAL EQU 0FH
DMAH EQU 10H
TXRDY EQU 01H
RXRDY EQU 02H
FDC_WR EQU 01H
DIRBUF EQU 0FD00H
CSVA EQU DIRBUF+128
CSVB EQU CSVA+16
ALVA EQU CSVB+16
ALVB EQU ALVA+31
WORKEND EQU ALVB+31
        ORG BIOS
; Standard 17-entry jump table
        JP BOOT
        JP WBOOT
        JP CONST
        JP CONIN
        JP CONOUT
        JP LIST
        JP PUNCH
        JP READER
        JP HOME
        JP SELDSK
        JP SETTRK
        JP SETSEC
        JP SETDMA
        JP READ
        JP WRITE
        JP LISTST
        JP SECTRAN
; Cold boot: initialize page zero state and external workspace.
BOOT:
        DI
        LD SP,TBUFF
        XOR A
        LD (IOBYTE),A
        LD (CDISK),A
        LD HL,DIRBUF
        LD DE,DIRBUF+1
        LD BC,WORKEND-DIRBUF-1
        LD (HL),A
        LDIR
        LD HL,BOOTMSG
        CALL PRINTMSG
        JP GOCPM
; Warm boot: reload CCP/BDOS only, physical sectors in order.
WBOOT:
        DI
        LD SP,TBUFF
        XOR A
        OUT (FDCD),A
        OUT (FDCT),A
        LD B,NSECTS
        LD DE,0002H
        LD HL,CCP
WBLOOP:
        LD A,D
        OUT (FDCT),A
        LD A,E
        OUT (FDCS),A
        LD A,L
        OUT (DMAL),A
        LD A,H
        OUT (DMAH),A
        CALL READ
        OR A
        JR NZ,WBERROR
        DEC B
        JP Z,GOCPM
        LD A,L
        ADD A,80H
        LD L,A
        JR NC,WBNOCARRY
        INC H
WBNOCARRY:
        INC E
        LD A,E
        CP SPT+1
        JR C,WBLOOP
        LD E,1
        INC D
        JR WBLOOP
WBERROR:
        LD HL,WBERRMSG
        CALL PRINTMSG
        JP WBOOT
; Install standard vectors, reset DMA, enter CCP.
GOCPM:
        LD A,0C3H
        LD (0000H),A
        LD HL,BIOS+3
        LD (0001H),HL
        LD (BDOSJP),A
        LD HL,BDOS
        LD (BDOSJP+1),HL
        LD BC,TBUFF
        CALL SETDMA
        LD A,(CDISK)
        LD C,A
        JP CCP
; Print NUL-terminated string at HL via CONOUT.
PRINTMSG:
        LD A,(HL)
        OR A
        RET Z
        LD C,A
        PUSH HL
        CALL CONOUT
        POP HL
        INC HL
        JR PRINTMSG
; Console and auxiliary services; preserve BC, DE, HL.
CONST:
        IN A,(CONSTA)
        AND RXRDY
        RET Z
        LD A,0FFH
        RET
CONIN:
        IN A,(CONSTA)
        AND RXRDY
        JR Z,CONIN
        IN A,(CONDAT)
        RET
CONOUT:
        IN A,(CONSTA)
        AND TXRDY
        JR Z,CONOUT
        LD A,C
        OUT (CONDAT),A
        RET
LIST:
        LD A,C
        OUT (PRTDAT),A
        RET
PUNCH:
        LD A,C
        OUT (AUXDAT),A
        RET
READER:
        IN A,(AUXDAT)
        RET
LISTST:
        IN A,(PRTSTA)
        OR A
        RET Z
        LD A,0FFH
        RET
; Disk services. Physical sectors are 1..26.
HOME:
        XOR A
        OUT (FDCT),A
        RET
SELDSK:
        LD HL,0000H
        LD A,C
        CP 2
        RET NC
        OUT (FDCD),A
        LD HL,DPHA
        OR A
        RET Z
        LD HL,DPHB
        RET
SETTRK:
        LD A,C
        OUT (FDCT),A
        RET
SETSEC:
        LD A,C
        OUT (FDCS),A
        RET
SETDMA:
        LD A,C
        OUT (DMAL),A
        LD A,B
        OUT (DMAH),A
        RET
READ:
        XOR A
        OUT (FDCOP),A
        IN A,(FDCST)
        RET
WRITE:
        LD A,FDC_WR
        OUT (FDCOP),A
        IN A,(FDCST)
        RET
; BC logical sector, DE table pointer; HL physical sector.
SECTRAN:
        LD A,D
        OR E
        JR NZ,SECTXL
        LD H,B
        LD L,C
        INC HL
        RET
SECTXL:
        LD H,D
        LD L,E
        ADD HL,BC
        LD L,(HL)
        LD H,0
        RET
; Messages
BOOTMSG:
        DB 0DH,0AH
        DB "64K CP/M 2.2",0DH,0AH
        DB "RP2350 CBIOS Ver.0.1",0DH,0AH,0
WBERRMSG:
        DB 0DH,0AH,"WBOOT: Read error, retrying",0DH,0AH,0
; Disk headers (mutable scratch words initialized by disk load).
DPHA:
        DW XLT,0,0,0,DIRBUF,DPB,CSVA,ALVA
DPHB:
        DW XLT,0,0,0,DIRBUF,DPB,CSVB,ALVB
DPB:
        DW SPT
        DB 3,7,0
        DW 242,63
        DB 0C0H,0
        DW 16,2
XLT:
        DB 1,7,13,19,25,5,11
        DB 17,23,3,9,15,21
        DB 2,8,14,20,26,6,12
        DB 18,24,4,10,16,22
CODEEND:
        DS 0FD00H-CODEEND,0
        END
