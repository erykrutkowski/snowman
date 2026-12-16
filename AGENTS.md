# Working on Snowman

* Read [the release runbook](doc/releasing.md) before preparing or publishing
  a release. It covers the branch layout, full tests, packaged CLI and GUI
  startup checks, checksums and verification of public downloads.
* Keep the original archive branches, release aliases and
  `recovered-20221208171505` frozen. Preserve author and committer records.
  See [the recovery evidence](doc/recovery.md) and [AUTHORS.md](AUTHORS.md).
* Develop on `recovered` and integrate into `master` for publication. Record
  the origin and reason for ports in [the engineering notes](doc/engineering.md).
* Use local Git and project tools. Check the configured author and destination
  before publishing. Keep credentials outside the repository and chat.
* Include all eight input targets in the Linux release. Keep tests based on
  trusted, reproducible examples. Never run the foreign input binaries.
