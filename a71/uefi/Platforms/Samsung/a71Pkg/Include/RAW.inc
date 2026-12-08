!if $(USE_CUSTOM_DISPLAY_DRIVER) == 1
  # The A71's own FHD+ AMOLED panel configuration, from its stock XBL.
  FILE FREEFORM = 92FA25C1-5EDD-4328-8924-A66F25F82500 {
    SECTION UI = "Panel_boe_amoled_fhd_plus_dsc_cmd.xml"
    SECTION RAW = Binaries/a71/QcomPkg/RawFiles/Panel_boe_amoled_fhd_plus_dsc_cmd.xml
  }
!endif

  FILE FREEFORM = A1E235DE-E825-4591-9623-C43175811826 {
    SECTION UI = "SecParti.cfg"
    SECTION RAW = Binaries/a71/QcomPkg/RawFiles/SecParti.cfg
  }

  # The device copy drops ABL from [AUTO]; the reference default auto-loads it
  # and PILDxe panics on a phone that has no abl partition.
  FILE FREEFORM = 21E9BDD9-6C3F-4F10-84A5-BBEC322741F1 {
    SECTION UI = "uefipil.cfg"
    SECTION RAW = a71Pkg/RawFiles/uefipil.cfg
  }

  FILE FREEFORM = 45FE4B7C-150C-45DA-A021-4BEB2048EC6F {
    SECTION UI = "QcomChargerCfg.cfg"
    SECTION RAW = Binaries/a71/QcomPkg/RawFiles/QcomChargerCfg.cfg
  }
