# Snowman authors and contributors

Snowman builds on SmartDec. The original source notices credit **Alexander
Chernov, Katerina Troshina, Yegor Derevenets, Alexander Fokin, Sergey Levin
and Leonid Tsvetkov**. Pavel Yushchenko recorded the initial public SmartDec
commit `0852409`. **Yegor Derevenets** developed Snowman and authored the
recovered snapshot, `6fed71c`. See [the original notices and third-party
licenses](doc/licenses.asciidoc) and the [integration credits](doc/engineering.md).

## Names recorded in the historical Git objects

The first count is for the 730 commits through the supplied ZIP. The second
includes those commits and the other preserved histories, counting each
commit ID once across all 20 branch heads and 13 original tag refs. Merges
are included. The table keeps each recorded author name, including aliases.
The counts measure commits, not the size or importance of the contribution.
Contributors credited in source headers, merge messages or bundled libraries
may have no individual Git commit in this repository.

| Recorded author | Through the ZIP | Complete archive |
|---|---:|---:|
| Yegor Derevenets | 696 | 712 |
| Markus Gothe | 0 | 92 |
| hlide | 0 | 23 |
| Johandros | 0 | 23 |
| mrexodia | 0 | 23 |
| Eveheeero | 0 | 20 |
| djaessel | 0 | 17 |
| Mr. eXoDia | 2 | 12 |
| Duncan Ogilvie | 5 | 9 |
| Fabian Freyer | 0 | 8 |
| Jeff Muizelaar | 5 | 5 |
| Alexey Svirchevsky | 4 | 4 |
| SerHack | 0 | 4 |
| Jeinzi | 3 | 3 |
| markus | 0 | 3 |
| chrisps | 2 | 2 |
| Karl Vogel | 2 | 2 |
| Marco Milanese | 2 | 2 |
| 7anner | 1 | 1 |
| AmesianX | 0 | 1 |
| archshift | 1 | 1 |
| Johannes Obermayr | 1 | 1 |
| Lenar Safin | 1 | 1 |
| Luca Weiss | 1 | 1 |
| Mathieu René | 1 | 1 |
| Mattiwatti | 0 | 1 |
| Pavel Yushchenko | 1 | 1 |
| radare | 1 | 1 |
| s0i37 | 1 | 1 |
| **Total** | **730** | **975** |

## Verification

The [source manifest](doc/sources.tsv) pins the original branch and tag
objects. The original commits preserve authors, committers, emails, dates,
parents and messages. The following commands show author and committer
details, including post-recovery work, without changing history.

```sh
python3 tools/verify_recovery.py
git log --format=fuller recovered-20221208171505
git log --all --format=fuller
git log --format=fuller recovered-20221208171505..recovered
```

The reconstruction commits are recorded under [Eryk Dawid Rutkowski](https://github.com/erykrutkowski). The
[recovery report](doc/recovery.md) explains how the exact ZIP tree was
identified. The [engineering notes](doc/engineering.md) distinguish code
ported from other contributors from newly written implementations.
