#include <Library/ConfigurationMapLib.h>

// SM-A715F: these values are the phone's own XBL config text
// (artifacts/android/BL/xbl.elf), not another Samsung port's. TzApps is
// 0x86D00000+0x04B00000 there. MemoryMapLib separately keeps the stock boot
// image's removed region (+0x2D00000) rather than the live tree's +0x5600000,
// because the longer range would overlap PIL Reserved (docs/verification.md).
// NumCpus 4 is the field Samsung fills on these boards (phoenix and a52q both
// say 4 with MaxCoreCnt 8): it is not the core count, NumActiveCores is.

STATIC
EFI_CONFIGURATION_ENTRY_DESCRIPTOR
gConfigurationDescriptor[] = {
  // Configuration Map
  {"NumCpusFuseAddr", 0x5C04C},
  {"EnableShell", 0x1},
  {"SharedIMEMBaseAddr", 0x146AA000},
  {"DloadCookieAddr", 0x01FD3000},
  {"DloadCookieValue", 0x10},
  {"NumCpus", 4},
  {"NumActiveCores", 8},
  {"MaxLogFileSize", 0x400000},
  {"USBHS1_Config", 0x0},
  {"UsbFnIoRevNum", 0x00010001},
  {"PwrBtnShutdownFlag", 0x0},
  {"Sdc1GpioConfigOn", 0x1E92},
  {"Sdc2GpioConfigOn", 0x1E92},
  {"Sdc1GpioConfigOff", 0xA00},
  {"Sdc2GpioConfigOff", 0xA00},
  {"EnableSDHCSwitch", 0x1},
  // Samsung TZ owns the UFS SMMU contexts; reprogramming them faults and resets
  // (Mu-Silicium PR #2001). The Samsung a52q platform has neither key.
  {"EnableUfsIOC", 0},
  {"UfsSmmuConfigForOtherBootDev", 0},
  {"SecurityFlag", 0xC4},
  {"TzAppsRegnAddr", 0x86D00000},
  {"TzAppsRegnSize", 0x04B00000},
  // Stock uefiplatLA.cfg (in xbl.elf) says 0: XBL does not sync its log to
  // the logfs partition in retail. Keep stock: this port never writes logfs;
  // its own log channel is the sec_log ring (/proc/last_kmsg).
  {"EnableLogFsSyncInRetail", 0x0},
  {"DetectRetailUserAttentionHotkey", 0x00},
  {"DetectRetailUserAttentionHotkeyCode", 0x17},
  {"EnableOEMSetupAppInRetail", 0x0},
  {"EnableMultiThreading", 1},
  {"MaxCoreCnt", 8},
  {"EarlyInitCoreCnt", 1},
  {"EnableDisplayThread", 0},
  {"AllowNonPersistentVarsInRetail", 0x1},
  {"EnableUefiSecAppDebugLogDump", 0x0},
  {"DDRInfoNotifyFlag", 0x0}
};

VOID
GetConfigurationMap (
  OUT EFI_CONFIGURATION_ENTRY_DESCRIPTOR **ConfigurationDescriptor,
  OUT UINT8                               *ConfigurationDescriptorCount)
{
  // Pass Data
  *ConfigurationDescriptor      = gConfigurationDescriptor;
  *ConfigurationDescriptorCount = ARRAY_SIZE (gConfigurationDescriptor);
}
