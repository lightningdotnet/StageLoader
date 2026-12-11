; Export stubs of the version.dll proxy. Each tail-jumps through a slot that DllMain
; fills from the real %SystemRoot%\System32\version.dll, so arguments pass through untouched.
OPTION CASEMAP:NONE

.data
PUBLIC g_version_real
g_version_real QWORD 15 DUP(0)

.code
STUB MACRO name, idx
name PROC
    jmp QWORD PTR [g_version_real + idx*8]
name ENDP
ENDM

STUB stub_GetFileVersionInfoA, 0
STUB stub_GetFileVersionInfoByHandle, 1
STUB stub_GetFileVersionInfoExA, 2
STUB stub_GetFileVersionInfoExW, 3
STUB stub_GetFileVersionInfoSizeA, 4
STUB stub_GetFileVersionInfoSizeExA, 5
STUB stub_GetFileVersionInfoSizeExW, 6
STUB stub_GetFileVersionInfoSizeW, 7
STUB stub_GetFileVersionInfoW, 8
STUB stub_VerFindFileA, 9
STUB stub_VerFindFileW, 10
STUB stub_VerInstallFileA, 11
STUB stub_VerInstallFileW, 12
STUB stub_VerQueryValueA, 13
STUB stub_VerQueryValueW, 14

END
