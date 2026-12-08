  INF MdeModulePkg/Core/Dxe/DxeMain.inf
  INF MdeModulePkg/Universal/PCD/Dxe/Pcd.inf
  INF ArmPkg/Drivers/CpuDxe/CpuDxe.inf
  INF MdeModulePkg/Core/RuntimeDxe/RuntimeDxe.inf
  INF MdeModulePkg/Universal/SecurityStubDxe/SecurityStubDxe.inf

  INF Binaries/a71/QcomPkg/Drivers/TzDxe/ScmDxeLA.inf
  INF Binaries/a71/QcomPkg/Drivers/TzDxe/TzDxeLA.inf

  INF MdeModulePkg/Universal/WatchdogTimerDxe/WatchdogTimer.inf
  INF MdeModulePkg/Universal/CapsuleRuntimeDxe/CapsuleRuntimeDxe.inf
  INF MdeModulePkg/Universal/ReportStatusCodeRouter/RuntimeDxe/ReportStatusCodeRouterRuntimeDxe.inf
  INF MdeModulePkg/Universal/StatusCodeHandler/RuntimeDxe/StatusCodeHandlerRuntimeDxe.inf
  INF MdeModulePkg/Universal/Variable/RuntimeDxe/VariableRuntimeDxe.inf
  INF EmbeddedPkg/EmbeddedMonotonicCounter/EmbeddedMonotonicCounter.inf
  INF EmbeddedPkg/SimpleTextInOutSerial/SimpleTextInOutSerial.inf
  INF MdeModulePkg/Universal/ResetSystemRuntimeDxe/ResetSystemRuntimeDxe.inf
  INF EmbeddedPkg/RealTimeClockRuntimeDxe/RealTimeClockRuntimeDxe.inf
  INF EmbeddedPkg/MetronomeDxe/MetronomeDxe.inf
  INF MdeModulePkg/Universal/PrintDxe/PrintDxe.inf
  INF MdeModulePkg/Universal/DevicePathDxe/DevicePathDxe.inf
  INF MdeModulePkg/Universal/Console/ConPlatformDxe/ConPlatformDxe.inf
  INF MdeModulePkg/Universal/Console/ConSplitterDxe/ConSplitterDxe.inf
  INF MdeModulePkg/Universal/Console/GraphicsConsoleDxe/GraphicsConsoleDxe.inf
  INF MdeModulePkg/Universal/HiiDatabaseDxe/HiiDatabaseDxe.inf

  INF Binaries/a71/QcomPkg/Drivers/EnvDxe/EnvDxe.inf

  INF ArmPkg/Drivers/ArmGicDxe/ArmGicDxe.inf
  INF ArmPkg/Drivers/TimerDxe/TimerDxe.inf

  INF Binaries/a71/QcomPkg/Drivers/ChipInfoDxe/ChipInfoDxe.inf
  INF Binaries/a71/QcomPkg/Drivers/SmemDxe/SmemDxe.inf
  INF Binaries/a71/QcomPkg/Drivers/ULogDxe/ULogDxe.inf
  INF Binaries/a71/QcomPkg/Drivers/NpaDxe/NpaDxe.inf
  INF Binaries/a71/QcomPkg/Drivers/CmdDbDxe/CmdDbDxe.inf
  INF Binaries/a71/QcomPkg/Drivers/RpmhDxe/RpmhDxe.inf
!if $(USE_CUSTOM_DISPLAY_DRIVER) == 1
  INF Binaries/a71/QcomPkg/Drivers/CPRDxe/CPRDxe.inf
!endif
  INF Binaries/a71/QcomPkg/Drivers/PdcDxe/PdcDxe.inf

  INF MdeModulePkg/Universal/Disk/DiskIoDxe/DiskIoDxe.inf
  INF MdeModulePkg/Universal/Disk/PartitionDxe/PartitionDxe.inf
  INF FatPkg/EnhancedFatDxe/Fat.inf
  INF MdeModulePkg/Universal/Disk/UnicodeCollation/EnglishDxe/EnglishDxe.inf

  INF Binaries/a71/QcomPkg/Drivers/DALSYSDxe/DALSYSDxe.inf
  INF Binaries/a71/QcomPkg/Drivers/ClockDxe/ClockDxe.inf
  INF Binaries/a71/QcomPkg/Drivers/HALIOMMUDxe/HALIOMMUDxe.inf
  INF Binaries/a71/QcomPkg/Drivers/HWIODxe/HWIODxe.inf
  INF Binaries/a71/QcomPkg/Drivers/GpiDxe/GpiDxe.inf
  INF Binaries/a71/QcomPkg/Drivers/I2CDxe/I2CDxe.inf
  INF Binaries/a71/QcomPkg/Drivers/SPMIDxe/SPMIDxe.inf
  INF Binaries/a71/QcomPkg/Drivers/SdccDxe/SdccDxe.inf
  # The A71's own UFSDxe (stock XBL DXE volume). The phoenix binary in this tree
  # resets the phone with TZBSP_ERR_FATAL_SMMU_FAULT as its entry point runs.
  INF Binaries/a71/QcomPkg/Drivers/UFSDxe/UFSDxe.inf
  INF Binaries/a71/QcomPkg/Drivers/TLMMDxe/TLMMDxe.inf
  INF Binaries/a71/QcomPkg/Drivers/Vib/Vib.inf

!if $(USE_CUSTOM_DISPLAY_DRIVER) == 1
  INF Binaries/a71/QcomPkg/Drivers/DisplayDxe/DisplayDxe.inf
!else
  INF SiliciumPkg/Drivers/SimpleFbDxe/SimpleFbDxe.inf
!endif

  INF Binaries/a71/QcomPkg/Drivers/PlatformInfoDxe/PlatformInfoDxe.inf
  INF Binaries/a71/QcomPkg/Drivers/ButtonsDxe/ButtonsDxe.inf
  INF Binaries/a71/QcomPkg/Drivers/PmicDxe/PmicDxeLa.inf
  # Phone keys as text input: stock ButtonsDxe polls them but publishes none.
  INF a71Pkg/Drivers/A71KeysDxe/A71KeysDxe.inf
  INF Binaries/a71/QcomPkg/Drivers/ChargerExDxe/ChargerExDxe.inf
  INF Binaries/a71/QcomPkg/Drivers/QcomChargerDxe/QcomChargerDxeLA.inf
  INF Binaries/a71/QcomPkg/Drivers/UsbPwrCtrlDxe/UsbPwrCtrlDxe.inf
  INF Binaries/a71/QcomPkg/Drivers/AdcDxe/AdcDxe.inf
  INF Binaries/a71/QcomPkg/Drivers/TsensDxe/TsensDxe.inf
  INF Binaries/a71/QcomPkg/Drivers/LimitsDxe/LimitsDxe.inf
  INF Binaries/a71/QcomPkg/Drivers/DDRInfoDxe/DDRInfoDxe.inf
  INF Binaries/a71/QcomPkg/Drivers/UsbfnDwc3Dxe/UsbfnDwc3Dxe.inf

  INF MdeModulePkg/Bus/Usb/UsbBusDxe/UsbBusDxe.inf
  INF MdeModulePkg/Bus/Usb/UsbKbDxe/UsbKbDxe.inf
  INF MdeModulePkg/Bus/Usb/UsbMassStorageDxe/UsbMassStorageDxe.inf

  INF Binaries/a71/QcomPkg/Drivers/UsbMsdDxe/UsbMsdDxe.inf
  INF Binaries/a71/QcomPkg/Drivers/UsbDeviceDxe/UsbDeviceDxe.inf
  INF Binaries/a71/QcomPkg/Drivers/UsbConfigDxe/UsbConfigDxe.inf
  INF Binaries/a71/QcomPkg/Drivers/HashDxe/HashDxe.inf
  INF Binaries/a71/QcomPkg/Drivers/CipherDxe/CipherDxe.inf
  INF Binaries/a71/QcomPkg/Drivers/RNGDxe/RngDxe.inf

  # UniXNU loader stack: decompressor for the uefi-chunks ramdisk, the
  # ramdisk Block I/O, the boot option registrar, the application itself and
  # the kernel loader. BdsDxe only boots EFI_APPLICATION images, so the
  # registrar has to have run before it.
  INF a71Pkg/Drivers/DecompressDxe/DecompressDxe.inf
  INF UniXNUPkg/Driver/UniXNURamDiskDxe/UniXNURamDiskDxe.inf
  INF UniXNUPkg/Driver/UniXNUDxe/UniXNUDxe.inf
  INF UniXNUPkg/Application/UniXNU/UniXNU.inf
  INF DarwinBootPkg/Driver/DarwinBoot.inf

  INF MdeModulePkg/Universal/BdsDxe/BdsDxe.inf

  INF Binaries/a71/QcomPkg/Drivers/PILDxe/PILDxe.inf
  INF Binaries/a71/QcomPkg/Drivers/ShmBridgeDxe/ShmBridgeDxeLA.inf
