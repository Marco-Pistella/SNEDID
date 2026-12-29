@ECHO OFF
REM ---------------------------------------------------------------------------
REM PRAMIN build script. Requires Borland TASM and TLINK in the PATH.
REM ---------------------------------------------------------------------------

SET PRG=PRAMIN

TASM %PRG%.ASM /m
IF ERRORLEVEL 1 GOTO ERROR
TLINK %PRG%.OBJ /t
IF ERRORLEVEL 1 GOTO ERROR
ECHO.
ECHO Build OK
DIR %PRG%.COM
GOTO END
:ERROR
ECHO.
ECHO Build FAILED
:END
IF EXIST %PRG%.OBJ DEL %PRG%.OBJ
IF EXIST %PRG%.MAP DEL %PRG%.MAP
IF EXIST %PRG%.EXE DEL %PRG%.EXE

