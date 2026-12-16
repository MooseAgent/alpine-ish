# Patches to iSH

`harness/` patches fix bugs of iSH's Linux command-line build that the
iOS app does not have. `scripts/build-ish.sh` applies them to the iSH used
for testing.

`upstream/` patches fix iSH itself. They are not in the iOS app; the
image cannot change it. They are here for anyone who builds iSH, and as
proposals for upstream. `scripts/build-ish.sh --upstream-fixes` builds
the test iSH with them, and the unit tests then match native output
except for rcpps/rsqrtps (which the hardware only approximates). With
them, numpy's FFT gives correct results.

| patch | fixes |
|---|---|
| 0001 | a gs prefix before an operand-size prefix was dropped |
| 0002 | cmpps was executed as cmppd; movlhps/movhlps read a general register as memory; shufps/shufpd overwrote the destination while reading it |
| 0003 | sigreturn kept the old CF and OF |

## License

These patches are changes to iSH (https://github.com/ish-app/ish), which
is licensed under GPLv3 with the additional terms in its `LICENSE.IOS`.
iSH with these patches applied is covered by iSH's license. The rest of
this repository is MIT.
