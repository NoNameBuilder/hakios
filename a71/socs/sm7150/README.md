# sm7150

Local SM7150 (Snapdragon 730) support snapshot for the Galaxy A71 port.

- `dts/sm7150.dtsi`: eight Kryo 470 cores, PSCI, GIC-500, generic timer,
  debug UART and UFS host as inventory. Values from
  `sm7150-mainline/linux` branch `next`.
- `configs/sm7150.config`: placeholder, no shared XNU option is enabled.
- `patches/xnu/series`: empty; no shared patch is needed yet.
- `soc.toml`: source repository and revision.

This is not a published `UniXNU-sm7150-common` repository. It is pinned through
`feeds.toml` as a local source, so `unixnu status` reports it as unpinned.
