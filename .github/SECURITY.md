# Security policy

## Report a vulnerability

Please do not open a public issue. Report the problem privately:
[open a draft advisory](https://github.com/ortwinrose/rose-events/security/advisories/new). Only you
and the maintainer can read it.

Name the version, the compiler and the operating system, and add a program that shows the problem if
you can. You can expect a first answer within a week. We publish the advisory together with the fix,
and name you in it if you wish.

## What counts as a vulnerability

A defect in the library that corrupts memory or causes a data race in a program that follows the
documentation. Examples are a handler that runs after `reset()` has returned, or a use-after-free
inside the library.

A crash of a program that breaks [what the library asks of it](../docs/rules.md) is not a
vulnerability of the library. If the documentation is unclear about it, please open an issue.

## Supported versions

Security fixes go into the latest release only.
