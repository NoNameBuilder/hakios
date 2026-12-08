##
#  Copyright (c) 2011 - 2022, ARM Limited. All rights reserved.
#  Copyright (c) 2014, Linaro Limited. All rights reserved.
#  Copyright (c) 2015 - 2020, Intel Corporation. All rights reserved.
#  Copyright (c) 2018, Bingxing Wang. All rights reserved.
#  Copyright (c) Microsoft Corporation.
#
#  SPDX-License-Identifier: BSD-2-Clause-Patent
##

################################################################################
#
# Defines Section - statements that will be processed to create a Makefile.
#
################################################################################
[Defines]
  PLATFORM_NAME                  = a71
  PLATFORM_GUID                  = B4D1C2A6-2E7F-4C4B-9A55-6A71F00DA715
  PLATFORM_VERSION               = 0.1
  DSC_SPECIFICATION              = 0x00010005
  OUTPUT_DIRECTORY               = Build/a71Pkg
  SUPPORTED_ARCHITECTURES        = AARCH64
  BUILD_TARGETS                  = RELEASE|DEBUG
  SKUID_IDENTIFIER               = DEFAULT
  FLASH_DEFINITION               = a71Pkg/a71.fdf
  USE_CUSTOM_DISPLAY_DRIVER      = 0

  #
  # 0 = SM7150
  # 1 = SM7150-AB
  # 2 = SM7150-AC
  #
  SOC_TYPE                       = 0

!include MooreaPkg/MooreaPkg.dsc.inc

[PcdsFixedAtBuild]
  #
  # Print INFO as well as errors. The loader stack explains itself at INFO
  # (UniXNULog) and sec_log is the only channel before the kernel starts, so a
  # silent failure there is indistinguishable from a missing driver.
  #
  gEfiMdePkgTokenSpaceGuid.PcdDebugPrintErrorLevel|0x80000040

  #
  # DxeCore would first ask for the PE image's preferred base (the HakiOS
  # loader is linked at 0xA1000000). On this phone that range is the
  # bootloader's reserved kernel window and Samsung's sec_log, so the request
  # fails inside ConvertPages over reserved memory and the loader never runs
  # (sec_log 2026-12-04: "ConvertPages: failed to find range A1000000 -
  # A1F99F"). The loader has relocations, so let DxeCore allocate anywhere and
  # relocate it instead of trying the preferred base at all.
  #
  gEfiMdeModulePkgTokenSpaceGuid.PcdImageLargeAddressLoad|FALSE

  #
  # DDR Memory
  #
  gArmTokenSpaceGuid.PcdSystemMemoryBase|0x80000000

  #
  # UEFI Stack
  #
  gArmPlatformTokenSpaceGuid.PcdCPUCoresStackBase|0x9FF90000
  gArmPlatformTokenSpaceGuid.PcdCPUCorePrimaryStackSize|0x40000

  #
  # SMBIOS
  #
  gSiliciumPkgTokenSpaceGuid.PcdSmbiosSystemManufacturer|"Samsung"
  gSiliciumPkgTokenSpaceGuid.PcdSmbiosSystemModel|"Galaxy A71"
  gSiliciumPkgTokenSpaceGuid.PcdSmbiosSystemRetailModel|"a71"
  gSiliciumPkgTokenSpaceGuid.PcdSmbiosSystemRetailSku|"SM-A715F"
  gSiliciumPkgTokenSpaceGuid.PcdSmbiosSystemBoardModel|"SM-A715F"

  #
  # Simple Frame Buffer
  #
  gSiliciumPkgTokenSpaceGuid.PcdFrameBufferWidth|1080
  gSiliciumPkgTokenSpaceGuid.PcdFrameBufferHeight|2400
  gSiliciumPkgTokenSpaceGuid.PcdFrameBufferColorDepth|32

  #
  # Platform PEI
  #
  gQcomPkgTokenSpaceGuid.PcdPlatformType|"WP"

[LibraryClasses]
  #
  # Memory Libraries
  #
  MemoryMapLib|a71Pkg/Library/MemoryMapLib/MemoryMapLib.inf

  #
  # QCOM Libraries
  #
  ConfigurationMapLib|a71Pkg/Library/ConfigurationMapLib/ConfigurationMapLib.inf

  #
  # Debug output: append the EDK2 log to Samsung's sec_log (read /proc/last_kmsg).
  #
  SerialPortLib|a71Pkg/Library/SecLogSerialPortLib/SecLogSerialPortLib.inf

  #
  # UniXNU ramdisk decoder (uefi-chunks) and the loader stack.
  #
  UefiDecompressLib|MdePkg/Library/BaseUefiDecompressLib/BaseUefiDecompressLib.inf
  FdtLib|MdePkg/Library/BaseFdtLib/BaseFdtLib.inf
  UniXNULib|UniXNUPkg/Library/UniXNULib/UniXNULib.inf

[Components]
  #
  # ACPI Tables
  #
  # a71 ACPI tables are not extracted yet.
  #a71/AcpiTables.inf

  #
  # UniXNU loader stack. Without these the payload never runs: the firmware
  # volume has no way to publish the ramdisk, register a boot option or start
  # DarwinBoot.
  #
  a71Pkg/Drivers/DecompressDxe/DecompressDxe.inf
  a71Pkg/Drivers/A71KeysDxe/A71KeysDxe.inf
  UniXNUPkg/Driver/UniXNURamDiskDxe/UniXNURamDiskDxe.inf
  UniXNUPkg/Driver/UniXNUDxe/UniXNUDxe.inf
  UniXNUPkg/Application/UniXNU/UniXNU.inf
  a71Pkg/Application/HakiShim/HakiShim.inf
  DarwinBootPkg/Driver/DarwinBoot.inf
