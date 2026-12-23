# Publish the recovery as a GitHub fork

Two things must survive. **GitHub creates the fork relationship** when you
use its Fork action. **Git preserves the history** when you push the original
objects through the recovered and archive refs. Creating a blank repository
or uploading the ZIP alone gives no fork relationship. See
[GitHub's fork instructions](https://docs.github.com/en/pull-requests/how-tos/work-with-forks/fork-a-repo)
and [how fork networks work](https://docs.github.com/en/pull-requests/reference/forks).

## Published recovery

[erykrutkowski/snowman](https://github.com/erykrutkowski/snowman) is a direct
fork of [yegord/snowman](https://github.com/yegord/snowman) in the SmartDec
network. Its default branch, `master`, publishes the same source tree as
`recovered` at publication time. A merge joins the recovered history to the
inherited empty commit `8c26cb1`, also saved at `archive/yegord/master`.
The original source is tagged `recovered-20221208171505`. Use `recovered`
to follow development from that snapshot. To publish a separate fork,
the instructions below use GitHub's default branch setting.

## 1. Choose the parent on GitHub

* If you want yegord as the immediate parent, check whether GitHub offers
  **Fork** on [yegord/snowman](https://github.com/yegord/snowman). It was
  archived with an empty master at collection time. Its single placeholder
  commit is preserved locally.
* A practical choice is [Eveheeero/snowman](https://github.com/Eveheeero/snowman/fork).
  GitHub reported it as a fork of yegord with the same network root,
  [smartdec/smartdec](https://github.com/smartdec/smartdec).
  Its `old` branch contains the exact ZIP commit. You can also fork
  SmartDec directly. The immediate parent displayed by GitHub can differ
  depending on that choice. SerHack's import is in a separate network.
* Choose your account or organization and an available name such as
  `snowman`. **Copy the default branch only** is sufficient because the
  remaining history will arrive from this checkout. If you already have
  a fork in this network, you can use it after checking for conflicting
  names in step 3.

Check that GitHub shows the fork relationship. Publishing into this public
network makes the included source and historical commits publicly accessible.
The workflow below leaves the parent's default branch intact.

## 2. Check the local copy

Start inside the supplied `snowman/` Git checkout. If you have the full
checkout, **skip the bundle restoration block**.

### Only if restoring from the bundle

In a directory containing the [Git bundle](https://git-scm.com/docs/git-bundle),
choose a new destination. A normal clone creates remote-tracking branches
for the archives. The loop gives them local names for the push.

```sh
git clone -b recovered snowman-recovered.bundle snowman-restored
cd snowman-restored
git fetch --tags origin
git for-each-ref --format='%(refname:strip=3)' refs/remotes/origin/archive/ |
while read -r branch
do
    git branch --no-track "$branch" "origin/$branch" || exit 1
done
```

### Verify before publishing

```sh
git status --short --branch
git remote -v
git fsck --full --no-dangling
python3 tools/verify_recovery.py
git for-each-ref --format='%(refname:short)' refs/heads/archive/
git rev-list --count recovered-20221208171505
git rev-list --count --branches='archive/*' --tags='archive/*'
```

Check for branch `recovered`, 20 local archive branches, 730 commits through
the snapshot and 975 distinct historical commits in the archive refs.
If the original ZIP is next to the checkout, also run
`python3 tools/verify_recovery.py --zip ../snowman-master-last-original.zip`.
These checks need a full clone. See [the inventory](recovery.md).

## 3. Preview and push to your fork

Replace `YOUR-ACCOUNT` and the repository name with the fork you just
verified. You can use its HTTPS clone URL if you authenticate that way.
The remote name `publish` keeps a restored bundle's `origin` separate.
If `publish` already exists, confirm its URL before using it.

```sh
git remote add publish git@github.com:YOUR-ACCOUNT/snowman.git
git remote get-url --push publish
git ls-remote --heads --tags publish
git push --dry-run --atomic publish \
    refs/heads/recovered:refs/heads/recovered \
    'refs/heads/archive/*:refs/heads/archive/*' \
    'refs/tags/archive/*:refs/tags/archive/*' \
    refs/tags/recovered-20221208171505:refs/tags/recovered-20221208171505 \
    'refs/tags/v0.*:refs/tags/v0.*'
```

Review the destination and refs. In the supplied checkout, the last pattern
selects eight original release aliases and the three tags from
`v0.2.0-rc.1` through `v0.2.0-rc.3`.
If you have added other `v0.*` tags,
review them before publishing. A rejection is a reason to compare both IDs.
The atomic push asks the server to accept the entire set together. Avoid
force pushes, mirroring and branch deletion. For a conflicting release alias,
the namespaced original survives under `archive/AmesianX/`. Resolve the
naming decision before proceeding if you need an exact copy of this layout.

When the preview is correct, run the push.

```sh
git push --atomic publish \
    refs/heads/recovered:refs/heads/recovered \
    'refs/heads/archive/*:refs/heads/archive/*' \
    'refs/tags/archive/*:refs/tags/archive/*' \
    refs/tags/recovered-20221208171505:refs/tags/recovered-20221208171505 \
    'refs/tags/v0.*:refs/tags/v0.*'
git fetch publish
git branch --set-upstream-to=publish/recovered recovered
```

## 4. Set the default branch and verify a fresh clone

In the fork's settings, [change the default branch](https://docs.github.com/en/repositories/configuring-branches-and-merges-in-your-repository/managing-branches-in-your-repository/changing-the-default-branch)
to `recovered`. This lets visitors see the recovery while keeping the
inherited branch. Check that the GitHub page still identifies the fork.

```sh
git rev-parse recovered
git clone "$(git remote get-url publish)" ../snowman-publish-check
cd ../snowman-publish-check
git fetch --tags origin
git branch --show-current
git rev-parse HEAD
git fsck --full --no-dangling
python3 tools/verify_recovery.py
```

The two printed commit IDs should match. The default branch should be
`recovered`. The script checks the remote-tracking archive branches and
original tag objects. A local bare-remote rehearsal covered the push,
default-branch switch and clone checks. GitHub permissions, rules and the
fork label can only be checked in your account.

Keep the recovery tag and archive refs frozen. Use topic branches from
`recovered` for future changes. Set your own Git author name and email
before creating new commits. The past author records need no rewriting.
