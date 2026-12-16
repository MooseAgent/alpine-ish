# Patches to iSH for testing

`harness/` fixes two bugs of iSH's Linux command-line build, which the
tests run on. The iOS app does not have them: timed futex waits use the
wrong clock, and poll on regular files hangs (epoll returns EPERM).
`scripts/build-ish.sh` applies them to the iSH commit under test
(`ISH_COMMIT`, the App Store build). They apply to both the App Store
build (1.3.2, build 494) and upstream master as of December 2026.

These patches are not part of the image and do not change iSH for users.

## License

These patches modify iSH (https://github.com/ish-app/ish), which is
licensed under GPLv3 with the additional terms in its `LICENSE.IOS`.
They are under the same terms. The rest of this repository is MIT.
