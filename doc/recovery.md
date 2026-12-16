# Recovering Snowman's source and history

The working branch `recovered` starts at **Yegor Derevenets's original commit
`6fed71ccb650ebd1db1141676e1af8166835819e`**. Its subject is *Parse ELF program
headers if sections are empty*. Git records 21 June 2021 as the author date and
23 June as the commit date. The reported capture date of the supplied archive,
8 December 2022 at 17:15:05, is a different event. The lightweight tag
`recovered-20221208171505` marks the exact source at that capture.

## Evidence

| Item | Observed value |
|---|---|
| Input supplied by the owner | `snowman-master-last-original.zip` |
| ZIP SHA-256 | `bf09d8393b241bc581edefbd49d1bd51b777415ec3e96f370e3ccedaa81edea9` |
| ZIP comment | `6fed71ccb650ebd1db1141676e1af8166835819e` |
| Git tree | `a0582e95b9d52ee4582f02f0cb25f5a178de87af` |
| Verified files | 1,032 matching paths and blob IDs, 1,002 regular and 30 executable |
| First ancestor | Pavel Yushchenko's SmartDec commit `085240927c1b9882efe6841a41945bc9077378ca` |
| Original history through the ZIP | 730 commits including merges |

[Eveheeero's old branch](https://github.com/Eveheeero/snowman/tree/old) holds
[the exact commit](https://github.com/Eveheeero/snowman/commit/6fed71ccb650ebd1db1141676e1af8166835819e).
It also survives in djaessel's ancestry. The archive comment led to a candidate.
Hashing every entry as a Git blob and checking its mode established the match
independently of the filename. This lets us keep the original author, committer,
dates, messages and parent IDs all the way back to SmartDec.

[The archived yegord branch](https://github.com/yegord/snowman/commit/8c26cb1979822f7afe9504c72c9f022e2418fd6e)
has a single root commit dated 9 March 2023 with an empty tree. Its message names
`59a9cd1eb47bd529368e23f43aced1ae33858300`. That object was absent from the
collected histories and GitHub did not serve it by ID. There is no verified
parent relationship to reconstruct from that message, or evidence here of what
caused the change. The ZIP establishes the captured version only.

## Inventory on 16 December 2026

The eight requested repositories exposed 19 branch heads and 13 tags, reaching
974 distinct commits. One additional comparison branch contributes one more
commit. The complete archive has 975 commits including 36 merges. Counts overlap
heavily across forks. The three roots are SmartDec, SerHack's import and the
empty yegord history. GitHub reported yegord as a fork of SmartDec, five of
the six other Snowman repositories as forks of yegord, and SerHack as independent.

The table uses paths under `archive/`. **Base only** and **tip only** count
commits reachable from one side of `6fed71c...tip` and absent on the other.
A zero in the last column means the entire branch history is already in the ZIP
commit. Files count recursive Git tree entries. [The manifest](sources.tsv)
pins every source ref, its exact object ID and its peeled commit ID.

| Branch | Tip | Files | Base only | Tip only |
|---|---|---:|---:|---:|
| [smartdec](https://github.com/smartdec/smartdec)/master | `0852409` | 585 | 729 | 0 |
| [yegord](https://github.com/yegord/snowman)/master | `8c26cb1` | 0 | 730 | 1 |
| [serhack](https://github.com/serhack/snowman)/main | `cc1ee97` | 1030 | 730 | 4 |
| [x64dbg](https://github.com/x64dbg/snowman)/master | `78a6868` | 1029 | 39 | 0 |
| x64dbg/margins-fix | `73a48e3` | 1034 | 181 | 0 |
| x64dbg/improvements | `69641a8` | 1034 | 186 | 2 |
| x64dbg/x64dbg-module | `8eca8f6` | 1045 | 10 | 36 |
| [djaessel](https://github.com/djaessel/snowman)/master | `cd8f995` | 1032 | 0 | 1 |
| djaessel/new_features | `9366e5d` | 1032 | 0 | 11 |
| djaessel/classner | `82f1a2b` | 1061 | 0 | 40 |
| [Eveheeero](https://github.com/Eveheeero/snowman)/old | `6fed71c` | 1032 | 0 | 0 |
| Eveheeero/master | `21d0e5d` | 406 | 0 | 20 |
| [AmesianX](https://github.com/AmesianX/snowman)/master | `be02226` | 1032 | 10 | 2 |
| AmesianX/highlighting | `4a43322` | 1029 | 41 | 3 |
| AmesianX/issue68 | `5309eb4` | 1038 | 71 | 0 |
| AmesianX/le | `6b928f4` | 1032 | 17 | 0 |
| AmesianX/output-ranges | `68db394` | 1041 | 58 | 18 |
| [lsm](https://github.com/lsm/snowman)/master | `94a0dc5` | 1046 | 103 | 0 |
| lsm/delayslot | `1732a17` | 1072 | 120 | 119 |
| [PhoenixDigitalFX](https://github.com/PhoenixDigitalFX/snowman/tree/parse-elf-program-headers)/parse-elf-program-headers | `73fb965` | 1032 | 1 | 1 |

Git stores branches and tags separately. Both have an `archive/<owner>/`
prefix here. The eight conventional release names from `v0.0.6` through
`v0.1.3` are aliases of the original annotated tag objects in AmesianX.
lsm's two identically named tags have different outer objects, preserved
separately. The classner release and both debugger tags also remain available.
No merges with unrelated roots were added to the working branch. This policy
preserves the other authors' commits even for changes excluded from the build.
See [integration decisions and research](engineering.md).

## Verifying attribution

The [author index](../AUTHORS.md) uses the recorded names from the
730-commit base and the 975-commit archive. On the follow-up audit,
the eight upstream repositories still advertised the exact 19 heads
and 13 tags listed here. The recheck compared the complete set of
historical commit IDs against the separate collection repository.
Git commit IDs cover the author, committer, parent IDs, tree and message.
The original object IDs and license files remain unchanged.

## Repeat the checks

In a full checkout of `recovered`, run the following. Omit the ZIP argument
if only Git history is available. The optional last command checks the original
eight clones saved by owner in a sibling directory. The script works offline.

```sh
git fsck --full --no-dangling
python3 tools/verify_recovery.py
python3 tools/verify_recovery.py --zip ../snowman-master-last-original.zip
python3 tools/verify_recovery.py --sources ../sources
```

To review a fork, use `git log` for ancestry and `git diff` for final tree
changes. A tree comparison is particularly useful for the independent SerHack
import. In a fresh clone use `origin/archive/...` for remote-tracking branches.
The following commands assume the supplied local branch layout.

```sh
git log --oneline recovered-20221208171505..recovered
git shortlog -sne recovered-20221208171505
git log --left-right --cherry-mark --oneline 6fed71c...archive/djaessel/classner
git diff --stat 6fed71c archive/serhack/main
git log --topo-order --numstat --format='%H %P %an %aI %s' --branches='archive/*' --tags='archive/*'
git log --no-merges -p --branches='archive/*' --tags='archive/*' -- . ':(exclude)src/3rd-party' | git patch-id --stable
```

The review compared branch trees, parents, changed paths and patch identities,
then examined the divergent implementations and selected changes with tests.
For example, the TEST instruction fixes `71e0fc8` and `a22a076` have the same
stable patch ID. A patch ID helps detect duplication but cannot establish
semantic equivalence. Generated tables and vendor code were included in the
tree comparison and excluded from the project patch comparison. The inventory
covers advertised heads and tags at collection time. Deleted branches, hidden
pull-request refs, releases, issues and other GitHub metadata are outside it.
