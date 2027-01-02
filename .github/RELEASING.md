# Releasing rose-events

This checklist is for the maintainer. A release is a tag `vX.Y.Z` on a commit of `main` whose CI is
green.

## 1. Choose the version

- [ ] Read the *Unreleased* section of the [changelog](../CHANGELOG.md). It must name every change
      that users can notice, and mark each one that breaks the API.
- [ ] Choose the number. A release that breaks the API or the ABI needs a new minor version until
      1.0, and a new major version afterwards.

## 2. Measure

Use the reference machine that the [Performance](../docs/explanation/performance.md) page names, with
nothing else running. Measure the previous release again in the same session. A difference then comes
from the library, not from the machine or the compiler.

- [ ] Build the previous release next to this one, with the same preset:

  ```sh
  git worktree add ../rose-events-previous vA.B.C
  for dir in . ../rose-events-previous; do
     (cd $dir && cmake --preset linux-benchmark &&
        cmake --build out/build/linux-benchmark --target benchEvents)
  done
  ```

- [ ] Run both programs alternately, twice each, on the performance cores:

  ```sh
  taskset -c 0-15 out/build/linux-benchmark/benchmarks/benchEvents --benchmark_repetitions=25
  ```

- [ ] Explain every difference above 10 %, or fix it.
- [ ] Save the output of this release as `benchmarks/results/X.Y.Z.txt`. Name the processor, the
      operating system, the compiler and the command at its top.
- [ ] Update the figures of the Performance page.

The first release has no previous one, so it only records its results.

## 3. Prepare the release commit

- [ ] Set the version in `CMakeLists.txt` and `vcpkg.json`.
- [ ] If the release breaks the ABI, rename `ROSE_EVENTS_ABI_NAMESPACE` in
      `include/rose-events/detail/PlatformDefs.h` and in `cpp.hint`.
- [ ] Set `GIT_TAG vX.Y.Z` in `README.md`, `docs/tutorial.md` and
      `examples/starter/CMakeLists.txt`.
- [ ] In the changelog, turn *Unreleased* into `[X.Y.Z] - YYYY-MM-DD`, add its link, and start a new
      *Unreleased* section.
- [ ] Set `version` and `date-released` in `CITATION.cff`.
- [ ] Run `scripts/check.sh`.
- [ ] Generate the reference and build the site: `mrdocs mrdocs.yml`, then
      `zensical build --strict`.
- [ ] Commit the changes as "Release X.Y.Z", and get them into `main`.

## 4. Release

- [ ] Start the workflows *Weekly*, *Consumer* and *CMake minimum* by hand on that commit.
- [ ] Wait until every workflow is green on it.
- [ ] Tag it: `git tag -a vX.Y.Z -m "rose-events X.Y.Z"`, then `git push origin vX.Y.Z`.
- [ ] Create the GitHub release from the tag. Its notes are the changelog's section of this version.
- [ ] Check that the workflow *Documentation* has published the site of this version.

## 5. After the release

- [ ] Take the library through the README's `FetchContent` example in an empty project.
- [ ] Update the vcpkg port and the Conan recipe.
- [ ] Remove the measured copy: `git worktree remove --force ../rose-events-previous`.
