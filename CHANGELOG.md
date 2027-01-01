# Changelog

This file lists the changes that users of the library can notice. Its format follows
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and the versions follow
[Semantic Versioning](https://semver.org). Until 1.0, a new minor version may break the API.

## [Unreleased]

The first release.

### Added

- `Event` calls its handlers on the emitting thread.
- `AsyncEvent` queues each emission per handler, and calls the handlers on a shared thread pool or on
  an executor of your choice.
- `Delegate` calls a single handler, which may return a result.
- `Subscription` unsubscribes when it is reset or destroyed. Afterwards, the handler never runs again.
- `Passkey` lets only a class itself create its objects, for receivers with a factory method.
- An exception hook receives the failures of handlers, with the place where each one subscribed.
- A CMake package, for static and shared builds.

[Unreleased]: https://github.com/ortwinrose/rose-events/commits/main
