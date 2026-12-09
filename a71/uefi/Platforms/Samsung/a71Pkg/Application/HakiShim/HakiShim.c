/** @file
  Start HakiOS from the UniXNU boot menu.

  The HakiOS loader is a UEFI application that expects its payload (kernel,
  boot arguments, identity) at a fixed physical address, copied there by the
  firmware before the loader runs.  This application does that copy and then
  starts the loader from that same copy:

    EFI/HakiOS/haki.payload   the XNUP container (tools/image.py build),
                              its first entry being the loader itself

  The loader is not read from the volume a second time: on the phone that
  volume is decompressed on demand, and the second read is what stopped the
  boot at "LoadImage begin".  Nor is it started through gBS->LoadImage any
  more: on the phone LoadImage of this loader installs the LoadedImage
  protocol and never returns, so StartLoaderMapped maps the PE by hand and
  calls its entry point directly (see there).

  Two ways the payload gets to PAYLOAD_BASE: the boot shim copies it there
  before the firmware starts (the mkboot.py boot image: payload appended
  after the firmware image, arch/arm64/boot/mkboot.py), and this
  application claims the pages and uses that copy (PayloadFromShim); or
  it reads EFI/HakiOS/haki.payload from a volume (ReadPayload). The shim
  copy needs no volume at all, which is the boot image's whole point.

  The payload is read straight into pages claimed at the loader's
  PAYLOAD_BASE.  Pool is not used: a pool request this size does not return on
  this platform.

  Copyright (c) 2026, UniXNU contributors. All rights reserved.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <Guid/FileInfo.h>
#include <IndustryStandard/PeImage.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/CacheMaintenanceLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/PrintLib.h>
#include <Library/SerialPortLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>
#include <Protocol/SimpleFileSystem.h>

//
// Must match PAYLOAD_BASE and PAYLOAD_MAX_SIZE of the HakiOS loader
// (arch/arm64/boot/src/conventions.h).  Rebuild the loader with
// -DPAYLOAD_BASE=... when this moves.
//
#define HAKIOS_PAYLOAD_BASE  (0xF0000000ULL)
#define HAKIOS_PAYLOAD_MAX   (0x04000000ULL)

#define HAKIOS_PAYLOAD_PATH  L"\\EFI\\HakiOS\\haki.payload"

//
// The screen cannot scroll back and a hang leaves only the last line.  Every
// step also goes to Samsung's sec_log buffer through SerialPortLib, which the
// kernel exposes as /proc/last_kmsg after a reset.  This is the same sink
// UniXNULog uses, so the shim and the boot manager share one persistent log.
//
STATIC
VOID
Trace (
  IN CONST CHAR8  *Format,
  ...
  )
{
  CHAR8    Line[224];
  VA_LIST  Args;
  UINTN    Prefix;
  UINTN    Size;

  Prefix = AsciiSPrint (Line, sizeof (Line), "HAKISHIM: ");
  VA_START (Args, Format);
  AsciiVSPrint (Line + Prefix, sizeof (Line) - Prefix, Format, Args);
  VA_END (Args);
  AsciiStrCatS (Line, sizeof (Line), "\r\n");
  Size = AsciiStrLen (Line);
  SerialPortWrite ((UINT8 *)Line, Size);

  if (gST->ConOut != NULL) {
    Print (L"%a", Line);
  }
}

//
// The volume that holds the HakiOS files: the one whose root opens the payload.
//
STATIC
EFI_STATUS
FindHakiosVolume (
  OUT EFI_FILE_PROTOCOL  **Root
  )
{
  EFI_STATUS                     Status;
  EFI_HANDLE                     *Handles;
  UINTN                          Count;
  UINTN                          Index;
  EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *FileSystem;
  EFI_FILE_PROTOCOL              *File;

  *Root = NULL;

  Status = gBS->LocateHandleBuffer (ByProtocol, &gEfiSimpleFileSystemProtocolGuid, NULL, &Count, &Handles);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  Status = EFI_NOT_FOUND;
  for (Index = 0; Index < Count; Index++) {
    if (EFI_ERROR (gBS->HandleProtocol (Handles[Index], &gEfiSimpleFileSystemProtocolGuid, (VOID **)&FileSystem))) {
      continue;
    }

    if (EFI_ERROR (FileSystem->OpenVolume (FileSystem, Root))) {
      continue;
    }

    if (!EFI_ERROR ((*Root)->Open (*Root, &File, HAKIOS_PAYLOAD_PATH, EFI_FILE_MODE_READ, 0))) {
      File->Close (File);
      Status = EFI_SUCCESS;
      break;
    }

    (*Root)->Close (*Root);
    *Root = NULL;
  }

  FreePool (Handles);
  return Status;
}

STATIC
EFI_STATUS
ReadPayload (
  IN  EFI_FILE_PROTOCOL  *Root,
  OUT VOID               **Payload,
  OUT UINTN              *PayloadSize
  )
{
  EFI_STATUS            Status;
  EFI_FILE_PROTOCOL     *File;
  EFI_FILE_INFO         *Info;
  UINTN                 InfoSize;
  UINTN                 Size;
  UINTN                 Pages;
  EFI_PHYSICAL_ADDRESS  Base;

  *Payload     = NULL;
  *PayloadSize = 0;

  Trace ("payload: open");
  Status = Root->Open (Root, &File, HAKIOS_PAYLOAD_PATH, EFI_FILE_MODE_READ, 0);
  if (EFI_ERROR (Status)) {
    Trace ("payload: open failed %r", Status);
    Print (L"HakiShim: open %s: %r\r\n", HAKIOS_PAYLOAD_PATH, Status);
    return Status;
  }
  Trace ("payload: opened");

  InfoSize = 0;
  Status   = File->GetInfo (File, &gEfiFileInfoGuid, &InfoSize, NULL);
  if (Status != EFI_BUFFER_TOO_SMALL) {
    File->Close (File);
    Trace ("payload: GetInfo(size) failed %r", Status);
    Print (L"HakiShim: payload GetInfo: %r\r\n", Status);
    return Status;
  }

  Info = AllocatePool (InfoSize);
  if (Info == NULL) {
    File->Close (File);
    return EFI_OUT_OF_RESOURCES;
  }

  Status = File->GetInfo (File, &gEfiFileInfoGuid, &InfoSize, Info);
  if (EFI_ERROR (Status)) {
    FreePool (Info);
    File->Close (File);
    Trace ("payload: GetInfo failed %r", Status);
    Print (L"HakiShim: payload GetInfo: %r\r\n", Status);
    return Status;
  }

  Size = (UINTN)Info->FileSize;
  FreePool (Info);

  if ((Size == 0) || (Size > HAKIOS_PAYLOAD_MAX)) {
    File->Close (File);
    Trace ("payload: bad size %u", (UINT32)Size);
    Print (L"HakiShim: payload is %u bytes, the loader's window is %u\r\n", (UINT32)Size, (UINT32)HAKIOS_PAYLOAD_MAX);
    return EFI_BAD_BUFFER_SIZE;
  }
  Trace ("payload: %u bytes", (UINT32)Size);

  Pages  = EFI_SIZE_TO_PAGES (Size);
  Base   = HAKIOS_PAYLOAD_BASE;
  Trace ("payload: allocate %u pages at %x", (UINT32)Pages, (UINT64)HAKIOS_PAYLOAD_BASE);
  Status = gBS->AllocatePages (AllocateAddress, EfiLoaderData, Pages, &Base);
  if (EFI_ERROR (Status)) {
    File->Close (File);
    Trace ("payload: allocate failed %r", Status);
    Print (L"HakiShim: no %u pages at %x: %r\r\n", (UINT32)Pages, (UINT64)HAKIOS_PAYLOAD_BASE, Status);
    return Status;
  }

  Trace ("payload: read begin");
  {
    UINTN  Off;

    Off = 0;
    while (Off < Size) {
      UINTN  Chunk;

      Chunk  = Size - Off;
      Status = File->Read (File, &Chunk, (VOID *)(UINTN)(Base + Off));
      if (EFI_ERROR (Status) || (Chunk == 0)) {
        break;
      }

      Off += Chunk;
    }

    if (!EFI_ERROR (Status) && (Off != Size)) {
      Status = EFI_INVALID_PARAMETER;
    }
  }

  File->Close (File);
  if (EFI_ERROR (Status)) {
    gBS->FreePages (Base, Pages);
    Trace ("payload: read failed %r", Status);
    Print (L"HakiShim: payload read: %r\r\n", Status);
    return Status;
  }
  Trace ("payload: read ok");

  *Payload     = (VOID *)(UINTN)Base;
  *PayloadSize = Size;

  Print (L"HakiShim: payload %u bytes at %x\r\n", (UINT32)Size, (UINT64)HAKIOS_PAYLOAD_BASE);
  return EFI_SUCCESS;
}

//
// The XNUP payload carries the very loader this shim starts, as its first
// entry.  StartLoaderMapped maps that in-memory copy by hand; no file path,
// volume lookup or FAT read for the loader itself (the second read is what
// stopped an earlier build at "LoadImage begin").
//
#define HAKIOS_XNUP_MAGIC  0x50554E58U  /* "XNUP" */
#define HAKIOS_XNUP_HEADER 24U          /* 16-byte name, length, reserved */

STATIC
EFI_STATUS
FindPayloadEntry (
  IN  VOID         *Payload,
  IN  UINTN        PayloadSize,
  IN  CONST CHAR8  *Name,
  OUT VOID         **Data,
  OUT UINTN        *Size
  )
{
  UINTN  At;
  UINTN  End;
  UINTN  Length = 0;

  *Data = NULL;
  *Size = 0;

  if ((Payload == NULL) || (PayloadSize < 8) ||
      (ReadUnaligned32 (Payload) != HAKIOS_XNUP_MAGIC)) {
    return EFI_NOT_FOUND;
  }

  End = 8 + (UINTN)ReadUnaligned32 ((UINT8 *)Payload + 4);
  if (End > PayloadSize) {
    return EFI_NOT_FOUND;
  }

  for (At = 8; At + HAKIOS_XNUP_HEADER <= End; At += HAKIOS_XNUP_HEADER + Length + ((-Length) & 15)) {
    Length = (UINTN)ReadUnaligned32 ((UINT8 *)Payload + At + 16);
    if (Length > End - At - HAKIOS_XNUP_HEADER) {
      break;
    }
    if (AsciiStrnCmp ((CHAR8 *)Payload + At, Name, 16) == 0) {
      *Data = (UINT8 *)Payload + At + HAKIOS_XNUP_HEADER;
      *Size = Length;
      return EFI_SUCCESS;
    }
  }

  return EFI_NOT_FOUND;
}

typedef EFI_STATUS (EFIAPI *LOADER_ENTRY) (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  );

//
// Map the loader PE32+ by hand and call its entry point directly.
//
// gBS->LoadImage of this loader never returns on the phone: sec_log shows the
// LoadedImage protocol installed and then nothing, before the "Loading
// driver at" line at the end of CoreLoadPeImage.  The loader does not use
// LoadedImage, DeviceHandle or FilePath (grep of its sources), and its entry
// is efi_main(image, st) in arch/arm64/boot/src/entry.c, so a manual map is
// equivalent: allocate SizeOfImage, copy headers and sections, apply the
// DIR64 base relocations for the delta against the link base, flush the
// icache, call the entry RVA with this image handle and gST.
//
STATIC
EFI_STATUS
StartLoaderMapped (
  IN EFI_HANDLE  ImageHandle,
  IN VOID        *Loader,
  IN UINTN       LoaderSize
  )
{
  EFI_IMAGE_DOS_HEADER       *Dos;
  EFI_IMAGE_FILE_HEADER      *Coff;
  EFI_IMAGE_OPTIONAL_HEADER64 *Opt;
  EFI_IMAGE_SECTION_HEADER   *Section;
  EFI_PHYSICAL_ADDRESS       Base;
  UINTN                      Pages;
  UINTN                      Index;
  INT64                      Delta;
  LOADER_ENTRY               Entry;
  EFI_STATUS                 Status;

  if (LoaderSize < sizeof (EFI_IMAGE_DOS_HEADER)) {
    return EFI_INVALID_PARAMETER;
  }

  Dos = Loader;
  if ((Dos->e_magic != EFI_IMAGE_DOS_SIGNATURE) ||
      ((UINTN)Dos->e_lfanew + sizeof (EFI_IMAGE_NT_HEADERS64) > LoaderSize))
  {
    Trace ("loader: bad PE header");
    return EFI_INVALID_PARAMETER;
  }

  Coff = (EFI_IMAGE_FILE_HEADER *)((UINT8 *)Loader + Dos->e_lfanew + sizeof (UINT32));
  Opt  = (EFI_IMAGE_OPTIONAL_HEADER64 *)((UINT8 *)Coff + sizeof (EFI_IMAGE_FILE_HEADER));
  if ((Coff->Machine != 0xAA64) || // IMAGE_FILE_MACHINE_ARM64
      (Opt->Magic != EFI_IMAGE_NT_OPTIONAL_HDR64_MAGIC) ||
      (Coff->SizeOfOptionalHeader < sizeof (EFI_IMAGE_OPTIONAL_HEADER64)))
  {
    Trace ("loader: not a PE32+ AArch64 image (machine %x magic %x)", Coff->Machine, Opt->Magic);
    return EFI_UNSUPPORTED;
  }

  //
  // Every table read below stays inside the entry's own bytes, and the image
  // is capped at the payload window: a corrupt header must fail here, not
  // copy or relocate wild while mapping.
  //
  {
    UINTN  SecOff;

    SecOff = (UINTN)Dos->e_lfanew + sizeof (UINT32) + sizeof (EFI_IMAGE_FILE_HEADER) +
             Coff->SizeOfOptionalHeader;
    if ((SecOff > LoaderSize) ||
        ((UINTN)Coff->NumberOfSections * sizeof (EFI_IMAGE_SECTION_HEADER) > LoaderSize - SecOff) ||
        (Opt->SizeOfHeaders > LoaderSize) || (Opt->SizeOfHeaders > Opt->SizeOfImage) ||
        (Opt->SizeOfImage == 0) || (Opt->SizeOfImage > HAKIOS_PAYLOAD_MAX) ||
        (Opt->AddressOfEntryPoint == 0) ||
        ((UINTN)Opt->AddressOfEntryPoint >= Opt->SizeOfImage))
    {
      Trace ("loader: headers/sections past the %u-byte entry, or image size %x absurd", (UINT32)LoaderSize, Opt->SizeOfImage);
      return EFI_INVALID_PARAMETER;
    }
  }

  Trace (
    "loader: PE entry=%x image=%x size=%x",
    Opt->AddressOfEntryPoint,
    (UINT32)Opt->ImageBase,
    Opt->SizeOfImage);

  //
  // Fixed address, not AllocateAnyPages: on the phone the any-pages search
  // never returned (sec_log ends at the PE trace above).  0xC0000000 sits in
  // "DRAM Above Kernel" (0xA2B00000..0x1FCB00000, conventional), clear of the
  // payload window at 0xF0000000 and of the kernel window the loader takes.
  // The payload copy at 0xF0000000 already proves fixed allocation works.
  //
  Pages = (Opt->SizeOfImage + 0xFFF) / 0x1000;
  Base  = 0xC0000000ULL;
  Trace ("loader: AllocateAddressPages %u at %x begin", (UINT32)Pages, (UINT32)Base);
  Status = gBS->AllocatePages (AllocateAddress, EfiLoaderCode, Pages, &Base);
  Trace ("loader: AllocatePages %u returned %r at %x", (UINT32)Pages, Status, (UINT32)Base);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  ZeroMem ((VOID *)(UINTN)Base, Opt->SizeOfImage);
  CopyMem ((VOID *)(UINTN)Base, Loader, Opt->SizeOfHeaders);

  Section = (EFI_IMAGE_SECTION_HEADER *)((UINT8 *)Opt + Coff->SizeOfOptionalHeader);
  for (Index = 0; Index < Coff->NumberOfSections; Index++) {
    if (Section[Index].SizeOfRawData == 0) {
      continue;
    }

    if (!(((UINTN)Section[Index].PointerToRawData + Section[Index].SizeOfRawData <= LoaderSize) &&
          ((UINTN)Section[Index].VirtualAddress <= Opt->SizeOfImage) &&
          ((UINTN)Section[Index].SizeOfRawData <= Opt->SizeOfImage - Section[Index].VirtualAddress)))
    {
      Trace ("loader: section past the entry or image, refusing to map a partial loader");
      gBS->FreePages (Base, Pages);
      return EFI_UNSUPPORTED;
    }

    CopyMem (
      (VOID *)((UINTN)Base + Section[Index].VirtualAddress),
      (UINT8 *)Loader + Section[Index].PointerToRawData,
      Section[Index].SizeOfRawData);
  }

  Trace ("loader: sections copied");

  Delta = (INT64)Base - (INT64)Opt->ImageBase;
  if (Delta != 0) {
    EFI_IMAGE_DATA_DIRECTORY    *Dir;
    EFI_IMAGE_BASE_RELOCATION   *Reloc;
    UINT8                       *RelocEnd;
    UINTN                       Fixed;

    Dir = &Opt->DataDirectory[EFI_IMAGE_DIRECTORY_ENTRY_BASERELOC];
    Trace ("loader: reloc dir va=%x size=%x delta=%x", Dir->VirtualAddress, Dir->Size, (UINT64)Delta);
    if ((Dir->VirtualAddress == 0) || (Dir->Size == 0)) {
      Trace ("loader: no relocation directory but delta != 0");
      gBS->FreePages (Base, Pages);
      return EFI_UNSUPPORTED;
    }

    if (((UINTN)Dir->VirtualAddress > Opt->SizeOfImage) ||
        ((UINTN)Dir->Size > Opt->SizeOfImage - Dir->VirtualAddress))
    {
      Trace ("loader: relocation directory past the image: refusing");
      gBS->FreePages (Base, Pages);
      return EFI_UNSUPPORTED;
    }

    Reloc    = (EFI_IMAGE_BASE_RELOCATION *)((UINTN)Base + Dir->VirtualAddress);
    RelocEnd = (UINT8 *)Reloc + Dir->Size;
    Fixed    = 0;
    while ((UINT8 *)Reloc < RelocEnd) {
      UINT16  *Entry16;
      UINTN   Count;
      UINTN   At;

      if (((UINTN)(RelocEnd - (UINT8 *)Reloc) < sizeof (EFI_IMAGE_BASE_RELOCATION)) ||
          (Reloc->SizeOfBlock < sizeof (EFI_IMAGE_BASE_RELOCATION)) ||
          ((UINTN)Reloc->SizeOfBlock > (UINTN)(RelocEnd - (UINT8 *)Reloc)))
      {
        Trace ("loader: relocation block does not fit the directory: refusing");
        gBS->FreePages (Base, Pages);
        return EFI_UNSUPPORTED;
      }

      Count  = (Reloc->SizeOfBlock - sizeof (EFI_IMAGE_BASE_RELOCATION)) / sizeof (UINT16);
      Entry16 = (UINT16 *)(Reloc + 1);
      for (At = 0; At < Count; At++) {
        if ((Entry16[At] >> 12) == EFI_IMAGE_REL_BASED_DIR64) {
          UINT64  *Target;
          UINTN   AtVa;

          AtVa    = (UINTN)Reloc->VirtualAddress + (Entry16[At] & 0xFFF);
          if ((AtVa > Opt->SizeOfImage) || (sizeof (UINT64) > Opt->SizeOfImage - AtVa)) {
            Trace ("loader: relocation target past the image: refusing");
            gBS->FreePages (Base, Pages);
            return EFI_UNSUPPORTED;
          }

          Target  = (UINT64 *)((UINTN)Base + AtVa);
          *Target = (UINT64)((INT64)*Target + Delta);
          Fixed++;
        }
      }

      Reloc = (EFI_IMAGE_BASE_RELOCATION *)((UINT8 *)Reloc + Reloc->SizeOfBlock);
    }

    Trace ("loader: %u DIR64 relocations applied", (UINT32)Fixed);
  }

  InvalidateInstructionCacheRange ((VOID *)(UINTN)Base, Opt->SizeOfImage);
  Trace ("loader: icache flushed, calling entry");

  Entry  = (LOADER_ENTRY)((UINTN)Base + Opt->AddressOfEntryPoint);
  Status = Entry (ImageHandle, gST);
  Trace ("loader: entry returned %r", Status);

  //
  // The loader is done. Free its pages so a retry from the menu can claim
  // the fixed address again instead of failing AllocateAddress on our own
  // earlier mapping.
  //
  gBS->FreePages (Base, Pages);
  return Status;
}

STATIC
EFI_STATUS
StartLoader (
  IN EFI_HANDLE  ImageHandle,
  IN VOID        *Payload,
  IN UINTN       PayloadSize
  )
{
  EFI_STATUS  Status;
  VOID        *Loader;
  UINTN       LoaderSize;

  Status = FindPayloadEntry (Payload, PayloadSize, "loader.efi", &Loader, &LoaderSize);
  if (EFI_ERROR (Status)) {
    Trace ("loader: no loader.efi in the payload: %r", Status);
    return Status;
  }
  Trace ("loader: %u bytes in the payload at %x", (UINT32)LoaderSize, (UINT64)(UINTN)Loader);

  Status = StartLoaderMapped (ImageHandle, Loader, LoaderSize);
  Print (L"HakiShim: loader returned %r\r\n", Status);
  return Status;
}

//
// The boot image's payload, already at PAYLOAD_BASE: the boot shim copied
// the XNUP container there before the firmware started (mkboot.py packs it
// after the firmware image; BootShim does the copy). Nothing is claimed:
// that range is Reserved in this platform's memory map
// (a71Pkg/Library/MemoryMapLib), so DXE never allocated over the copy and
// AllocatePages(AllocateAddress) over Reserved would only fail. The
// caller must not free it either. A boot image built without a payload
// (shim copy skipped) leaves no XNUP magic there and falls back to the
// volume file.
//
STATIC
EFI_STATUS
PayloadFromShim (
  OUT VOID   **Payload,
  OUT UINTN  *PayloadSize
  )
{
  UINTN  Size;

  *Payload     = NULL;
  *PayloadSize = 0;

  if (ReadUnaligned32 ((VOID *)(UINTN)HAKIOS_PAYLOAD_BASE) != HAKIOS_XNUP_MAGIC) {
    return EFI_NOT_FOUND;
  }
  Size = (UINTN)ReadUnaligned32 ((VOID *)(UINTN)(HAKIOS_PAYLOAD_BASE + 4)) + 8;
  if ((Size <= 8) || (Size > HAKIOS_PAYLOAD_MAX)) {
    Trace ("payload: shim copy has bad size %u", (UINT32)Size);
    return EFI_NOT_FOUND;
  }

  Trace ("payload: shim copy %u bytes at %x", (UINT32)Size, (UINT64)HAKIOS_PAYLOAD_BASE);
  *Payload     = (VOID *)(UINTN)HAKIOS_PAYLOAD_BASE;
  *PayloadSize = Size;
  return EFI_SUCCESS;
}

EFI_STATUS
EFIAPI
HakiShimEntry (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS                 Status;
  EFI_FILE_PROTOCOL          *Root;
  VOID                       *Payload;
  UINTN                      PayloadSize;
  BOOLEAN                    FromShim;

  Trace ("entry");
  Root     = NULL;
  FromShim = FALSE;

  Status = PayloadFromShim (&Payload, &PayloadSize);
  if (!EFI_ERROR (Status)) {
    FromShim = TRUE;
  }
  if (EFI_ERROR (Status)) {
    Status = FindHakiosVolume (&Root);
    if (EFI_ERROR (Status)) {
      Trace ("no volume with payload: %r", Status);
      Print (L"HakiShim: no volume with %s: %r\r\n", HAKIOS_PAYLOAD_PATH, Status);
      return Status;
    }
    Trace ("volume found");

    Status = ReadPayload (Root, &Payload, &PayloadSize);
  }

  if (!EFI_ERROR (Status)) {
    Status = StartLoader (ImageHandle, Payload, PayloadSize);
    if (!FromShim) {
      gBS->FreePages ((EFI_PHYSICAL_ADDRESS)(UINTN)Payload, EFI_SIZE_TO_PAGES (PayloadSize));
    }
  }

  if (Root != NULL) {
    Root->Close (Root);
  }
  Trace ("exit %r", Status);
  return Status;
}
