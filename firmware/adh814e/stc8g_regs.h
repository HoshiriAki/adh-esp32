/*
 * stc8g_regs.h  --  Minimal STC8G series (8051) SFR / SBIT definitions
 *
 * Target : STC8G2K48S4  (LQFP48, 48 KB flash, 2 KB xdata SRAM)
 * Tool   : SDCC (mcs51), --model-small
 *
 * Only the registers actually used by this firmware are declared, so the file
 * keeps working on any STC8G part.  Addresses follow the STC8G register map
 * (identical to STC8A/STC8H for these peripherals).
 *
 * Never include this header from a host (gcc) build; board_config.h includes
 * it only when BOARD_HOST_TEST is 0.
 */
#ifndef STC8G_REGS_H
#define STC8G_REGS_H

/* ------------------------------------------------------------------ */
/* Byte-wide SFRs                                                     */
/* ------------------------------------------------------------------ */
__sfr __at (0x80) P0;
__sfr __at (0x81) SP;
__sfr __at (0x82) DPL;
__sfr __at (0x83) DPH;
__sfr __at (0x84) S4CON;      /* UART4 control  (unused, kept for map)  */
__sfr __at (0x85) S4BUF;      /* UART4 buffer   (unused)                */
__sfr __at (0x87) PCON;
__sfr __at (0x88) TCON;
__sfr __at (0x89) TMOD;
__sfr __at (0x8A) TL0;
__sfr __at (0x8B) TL1;
__sfr __at (0x8C) TH0;
__sfr __at (0x8D) TH1;
__sfr __at (0x8E) AUXR;
__sfr __at (0x8F) INTCLKO;
__sfr __at (0x90) P1;
__sfr __at (0x91) P1M1;
__sfr __at (0x92) P1M0;
__sfr __at (0x93) P0M1;
__sfr __at (0x94) P0M0;
__sfr __at (0x95) P2M1;
__sfr __at (0x96) P2M0;
__sfr __at (0x98) SCON;       /* UART1 control  (reserved for STC-ISP)  */
__sfr __at (0x99) SBUF;       /* UART1 buffer   (reserved for STC-ISP)  */
__sfr __at (0x9A) S2CON;      /* UART2 control  (unused)                */
__sfr __at (0x9B) S2BUF;      /* UART2 buffer   (unused)                */
__sfr __at (0xA0) P2;
__sfr __at (0xA2) P_SW1;      /* peripheral pin switch 1                */
__sfr __at (0xA8) IE;
__sfr __at (0xAC) S3CON;      /* UART3 control  <-- RS485 port          */
__sfr __at (0xAD) S3BUF;      /* UART3 buffer   <-- RS485 port          */
__sfr __at (0xAF) IE2;
__sfr __at (0xB0) P3;
__sfr __at (0xB1) P3M1;
__sfr __at (0xB2) P3M0;
__sfr __at (0xB3) P4M1;
__sfr __at (0xB4) P4M0;
__sfr __at (0xB5) IP2;
__sfr __at (0xB7) IPH;
__sfr __at (0xB8) IP;
__sfr __at (0xBA) P_SW2;      /* peripheral pin switch 2 / EAXFR        */
__sfr __at (0xC0) P4;
__sfr __at (0xC1) WDT_CONTR;  /* hardware watchdog                      */
__sfr __at (0xC8) P5;
__sfr __at (0xC9) P5M1;
__sfr __at (0xCA) P5M0;
__sfr __at (0xCB) P6M1;
__sfr __at (0xCC) P6M0;
__sfr __at (0xD0) PSW;
__sfr __at (0xD1) T4T3M;      /* Timer3 / Timer4 mode                   */
__sfr __at (0xD2) T4H;
__sfr __at (0xD3) T4L;
__sfr __at (0xD4) T3H;
__sfr __at (0xD5) T3L;
__sfr __at (0xD6) T2H;        /* Timer2 reload high   <-- UART3 baud    */
__sfr __at (0xD7) T2L;        /* Timer2 reload low    <-- UART3 baud    */
__sfr __at (0xE0) ACC;
__sfr __at (0xE8) P6;
__sfr __at (0xF0) B;
__sfr __at (0xF8) P7;
__sfr __at (0xFF) RSTCFG;     /* reset-source configuration             */

/* ------------------------------------------------------------------ */
/* Bit-addressable bits                                               */
/*                                                                    */
/* 8051 bit addresses 0x80..0xFF live in a different address space    */
/* from byte addresses 0x80..0xFF, so "S3CON @0xAC" and "ES @0xAC"    */
/* (which is IE.4) do not collide.                                    */
/* ------------------------------------------------------------------ */

/* P0 -- pins 43..48 area (RXD3/TXD3 + 74HC595 control) */
__sbit __at (0x80) P00;       /* RXD3  (RS485, UART3 default mapping)    */
__sbit __at (0x81) P01;       /* TXD3  (RS485, UART3 default mapping)    */
__sbit __at (0x82) P02;       /* 74HC595 SER                             */
__sbit __at (0x83) P03;       /* 74HC595 /OE                             */
__sbit __at (0x84) P04;       /* 74HC595 RCLK                            */
__sbit __at (0x85) P05;       /* 74HC595 SRCLK                           */
__sbit __at (0x86) P06;
__sbit __at (0x87) P07;

/* P1 -- DIP switch inputs (assumed) */
__sbit __at (0x90) P10;
__sbit __at (0x91) P11;
__sbit __at (0x92) P12;
__sbit __at (0x93) P13;

/* P2 -- status LEDs (assumed) */
__sbit __at (0xA0) P20;
__sbit __at (0xA1) P21;
__sbit __at (0xA2) P22;
__sbit __at (0xA3) P23;

/* P4 -- RS485 direction control.  P4 = 0xC0 is bit-addressable, so
 * P4.0..P4.7 = bit addresses 0xC0..0xC7.  P4.6 (MCU pin 42) drives the
 * DE//RE node of U2 through R12; see board_config.h section 4. */
__sbit __at (0xC0) P40;
__sbit __at (0xC1) P41;
__sbit __at (0xC2) P42;
__sbit __at (0xC3) P43;
__sbit __at (0xC4) P44;
__sbit __at (0xC5) P45;
__sbit __at (0xC6) P46;
__sbit __at (0xC7) P47;

/* P5 -- one 74HC595 signal lives here on the LQFP48 package.
 * P5 = 0xC8 is bit-addressable, so P5.2 = bit 0xCA.  (Byte address 0xCA is
 * P5M0; bit addresses and byte addresses are separate 8051 spaces.) */
__sbit __at (0xC8) P50;
__sbit __at (0xC9) P51;
__sbit __at (0xCA) P52;
__sbit __at (0xCB) P53;
__sbit __at (0xCC) P54;
__sbit __at (0xCD) P55;

/* TCON: TR0 = TCON.4, TF0 = TCON.5, TR1 = TCON.6, TF1 = TCON.7 */
__sbit __at (0x8C) TR0;
__sbit __at (0x8D) TF0;
__sbit __at (0x8E) TR1;
__sbit __at (0x8F) TF1;

/* IE:  EX0=IE.0 ET0=IE.1 EX1=IE.2 ET1=IE.3 ES=IE.4 EADC=IE.5
 *      ELVD=IE.6 EA=IE.7 */
__sbit __at (0xA8) EX0;
__sbit __at (0xA9) ET0;
__sbit __at (0xAA) EX1;
__sbit __at (0xAB) ET1;
__sbit __at (0xAC) ES;        /* UART1 interrupt enable                  */
__sbit __at (0xAD) EADC;
__sbit __at (0xAE) ELVD;
__sbit __at (0xAF) EA;

/* IP:  PX0=IP.0 PT0=IP.1 PX1=IP.2 PT1=IP.3 PS=IP.4 */
__sbit __at (0xB9) PT0;
__sbit __at (0xBC) PS;

/* ------------------------------------------------------------------ */
/* Register bit masks                                                 */
/* ------------------------------------------------------------------ */
#define AUXR_T0x12    0x80    /* Timer0 1T mode                         */
#define AUXR_T1x12    0x40    /* Timer1 1T mode                         */
#define AUXR_T2R      0x10    /* Timer2 run                             */
#define AUXR_T2_C_T   0x08    /* Timer2 counter mode                    */
#define AUXR_T2x12    0x04    /* Timer2 1T mode                         */
#define AUXR_EXTRAM   0x02    /* 1 = internal extended RAM enabled      */

#define S3CON_S3SM0   0x80    /* 0 = 8-bit UART, 1 = 9-bit UART         */
#define S3CON_S3ST3   0x40    /* baud source: 0 = Timer2, 1 = Timer3    */
#define S3CON_S3SM2   0x20    /* multi-machine / 9th-bit filter         */
#define S3CON_S3REN   0x10    /* receive enable                         */
#define S3CON_S3TB8   0x08
#define S3CON_S3RB8   0x04
#define S3CON_S3TI    0x02    /* TX flag: set at the START of the stop bit */
#define S3CON_S3RI    0x01    /* RX data available, cleared by software */

/* P_SW2 (0xBA) bit masks.  EAXFR must be set before touching the 0xFE00+
 * XFR registers (PxSR/PxDR/PxIE/PxNCS), which this firmware does not use. */
#define PSW2_EAXFR    0x80
#define PSW2_S2_S     0x01    /* UART2 pins: 0 = P1.0/P1.1, 1 = P4.6/P4.7 */
#define PSW2_S3_S     0x02    /* UART3 pins: 0 = P0.0/P0.1, 1 = P5.0/P5.1 */

/* WDT_CONTR bits: [7] FLAG [6] - [5] EN [4] CLR [3] IDL [2:0] PS */
#define WDT_FLAG      0x80    /* set after a watchdog reset             */
#define WDT_EN        0x20    /* enable the watchdog                    */
#define WDT_CLR       0x10    /* write 1 to reload the counter          */
#define WDT_IDL       0x08    /* keep counting while the core idles     */

/* Interrupt numbers (STC8G family) */
#define IRQ_TIMER0    1
#define IRQ_UART1     4
#define IRQ_UART2     8
#define IRQ_TIMER2    12
#define IRQ_UART3     17       /* vector 0x008B                   */
#define IRQ_TIMER3    19
#define IRQ_TIMER4    20

#endif /* STC8G_REGS_H */
