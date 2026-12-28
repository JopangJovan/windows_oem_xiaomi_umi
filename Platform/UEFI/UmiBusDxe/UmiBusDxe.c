/** @file
  Xiaomi Mi 10 (umi): switches on the clocks and pins of the I2C connections that Windows uses through Qualcomm's qci2c
  (QUPv3 wrapper 1: serial engine 3 = i2c@a8c000 vibration, serial engine 5 = i2c@a94000 touch).

  The firmware leaves the wrapper's register clock (s_ahb) off, and the first access of qci2c would be a bus error.
  Offsets and bits: Linux gcc-sm8250.c (GCC_APCS_CLOCK_BRANCH_ENA_VOTE_1) and the Mi 10 device tree.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#include <Uefi.h>
#include <Library/ArmLib.h>
#include <Library/DebugLib.h>
#include <Library/IoLib.h>
#include <Library/UefiBootServicesTableLib.h>

#define GCC_VOTE_1        0x00152008U
#define   QUP1_CORE_2X    BIT18
#define   QUP1_CORE       BIT19
#define   QUP1_M_AHB      BIT20
#define   QUP1_S_AHB      BIT21
#define   QUP1_S3         BIT25
#define   QUP1_S5         BIT27
#define TLMM_SOUTH        0x0F500000U
#define   PIN_CFG(n)      (TLMM_SOUTH + (n) * 0x1000U)
#define   FUNC_QUP        (1U << 2)      /* function 1, 2 mA, no pull */

#define APPS_SMMU         0x15000000U
#define   QUP1_GPI_SID    0x56U          /* iommus of gpi-dma@a00000 */
#define QUP1_SE_SID        0x43U          /* the data buffers: fetched by the wrapper itself */

STATIC EFI_EVENT  mExitEvent;

/* DMA of the touch connection: the SMMU faults streams it has no entry for (sCR0.USFCFG). Gives the stream a context with
   translation off, the same way as the Wi-Fi driver does for PCIe. */
STATIC VOID
AllowTouchDma (IN UINT32 Sid)
{
  STATIC BOOLEAN  Used[256];
  UINT32   Idr1   = MmioRead32 (APPS_SMMU + 0x24);
  UINT32   Num    = MmioRead32 (APPS_SMMU + 0x20) & 0xFF;
  UINT32   NumCb  = Idr1 & 0xFF;
  UINT32   Page   = (Idr1 >> 31) ? 0x10000U : 0x1000U;
  UINT32   Pages  = 2U << ((Idr1 >> 28) & 7);
  UINT32   Free   = MAX_UINT32;
  UINT32   Index, Smr, Cb;
  UINT32   CbBase = 0;

  for (Index = 0; Index < 256; Index++) {
    Used[Index] = FALSE;
  }

  for (Index = 0; Index < Num && Index < 128; Index++) {
    Smr = MmioRead32 (APPS_SMMU + 0x800 + 4 * Index);
    if (Smr & BIT31) {
      Used[MmioRead32 (APPS_SMMU + 0xC00 + 4 * Index) & 0xFF] = TRUE;
      if (((Smr ^ Sid) & 0x7FFF & ~(Smr >> 16)) == 0) {
        return;   /* already there */
      }
    } else if (Free == MAX_UINT32) {
      Free = Index;
    }
  }

  for (Cb = 0; Cb < NumCb; Cb++) {
    CbBase = (Pages + Cb) * Page;
    if (CbBase + 0x1000 > 0xD0000) {
      return;
    }
    if (!Used[Cb] && (MmioRead32 (APPS_SMMU + CbBase) & 1) == 0) {
      break;
    }
  }

  if (Free == MAX_UINT32 || Cb >= NumCb) {
    return;
  }

  MmioWrite32 (APPS_SMMU + CbBase, 0);                              /* SCTLR.M = 0 */
  MmioWrite32 (APPS_SMMU + Page + 0x800 + 4 * Cb, 1);               /* CBA2R: 64-bit */
  MmioWrite32 (APPS_SMMU + Page + 4 * Cb, 0x0F210000);              /* CBAR */
  MmioWrite32 (APPS_SMMU + 0xC00 + 4 * Free, Cb);                   /* S2CR: this context */
  ArmDataSynchronizationBarrier ();
  MmioWrite32 (APPS_SMMU + 0x800 + 4 * Free, BIT31 | Sid); /* SMR */
  ArmDataSynchronizationBarrier ();
}

STATIC VOID
BusOn (VOID)
{
  MmioOr32 (GCC_VOTE_1, QUP1_CORE_2X | QUP1_CORE | QUP1_M_AHB | QUP1_S_AHB | QUP1_S3 | QUP1_S5);
  ArmDataSynchronizationBarrier ();
  MmioWrite32 (PIN_CFG (60), FUNC_QUP);   /* vibration SDA */
  MmioWrite32 (PIN_CFG (61), FUNC_QUP);   /* vibration SCL */
  MmioWrite32 (PIN_CFG (36), FUNC_QUP);   /* touch SDA */
  MmioWrite32 (PIN_CFG (37), FUNC_QUP);   /* touch SCL */
  ArmDataSynchronizationBarrier ();
  AllowTouchDma (QUP1_GPI_SID);   /* command and event rings */
  AllowTouchDma (QUP1_SE_SID);    /* data */
}

STATIC VOID EFIAPI
OnExitBootServices (IN EFI_EVENT Event, IN VOID *Context)
{
  BusOn ();   /* again: other firmware drivers may have switched clocks off */
}

EFI_STATUS EFIAPI
UmiBusEntry (IN EFI_HANDLE ImageHandle, IN EFI_SYSTEM_TABLE *SystemTable)
{
  BusOn ();
  return gBS->CreateEvent (EVT_SIGNAL_EXIT_BOOT_SERVICES, TPL_CALLBACK, OnExitBootServices, NULL, &mExitEvent);
}
