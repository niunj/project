# NTIA ITS P.528 reference kernel

Source pinned to [NTIA/p528 commit 34c6e281](https://github.com/NTIA/p528/tree/34c6e281ce9fe089ca06d915bb9061cb57750a52). The C++ kernel includes the reference atmospheric routines and excludes the Windows driver, GUI and .NET bindings. See `LICENSE.md` for the NTIA release and attribution.

2026-11-29 portability changes for this static build put the reference sources in a private C++ namespace, remove Windows DLL export annotations, add header guards and explicitly include the standard math header. The numerical expressions and upstream table coefficients are retained.
