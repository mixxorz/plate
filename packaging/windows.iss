#define Plugin "{commonappdata}\obs-studio\plugins\plate"

[Setup]
AppId=com.github.mixxorz.plate
AppName=Plate for OBS Studio
AppVersion={#PlateVersion}
VersionInfoVersion={#PlateVersion}.0
AppPublisher=mixxorz
AppSupportURL=https://github.com/mixxorz/plate
AppMutex=OBSStudioCore
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
PrivilegesRequired=admin
DefaultDirName={reg:HKLM64\SOFTWARE\OBS Studio,|{autopf}\obs-studio}
DisableDirPage=no
AppendDefaultDirName=no
DirExistsWarning=no
DisableProgramGroupPage=yes
UninstallFilesDir={autopf}\Plate for OBS Studio
OutputDir=..
OutputBaseFilename=plate-windows-x64-setup
WizardStyle=modern

[Messages]
WizardSelectDir=Select OBS Studio
ReadyMemoDir=OBS Studio folder
SelectDirLabel3=Select your installed OBS Studio folder.
SelectDirDesc=Which OBS Studio installation do you use?
SelectDirBrowseLabel=Plate uses the shared plugin folder in ProgramData for all users. Close OBS before continuing. For portable OBS, cancel and use the Plate ZIP.

[Files]
Source: "..\dist\obs-plugins\64bit\plate.dll"; DestDir: "{code:PluginFolder}"; Flags: ignoreversion

; Migrate the manual ZIP and the other OBS loader generation. Never remove a tree.
[InstallDelete]
Type: files; Name: "{app}\obs-plugins\64bit\plate.dll"
Type: files; Name: "{#Plugin}\bin\64bit\plate.dll"; Check: Modern
Type: files; Name: "{#Plugin}\plate.dll"; Check: not Modern

[Code]
var
  Major: Cardinal;

function Modern: Boolean;
begin
  Result := Major >= 33;
end;

function PluginFolder(Param: String): String;
begin
  Result := ExpandConstant('{#Plugin}');
  if not Modern then Result := Result + '\bin\64bit';
end;

// obs64.exe can also be an ARM64 binary. Read the PE machine without executing it.
function IsAMD64(const Path: String): Boolean;
var
  FileStream: TFileStream;
  Bytes: AnsiString;
begin
  Result := False;
  try
    FileStream := TFileStream.Create(Path, fmOpenRead or fmShareDenyNone);
    try
      SetLength(Bytes, 6);
      FileStream.Position := $3C;
      FileStream.ReadBuffer(Bytes, 4);
      FileStream.Position := Ord(Bytes[1]) + Ord(Bytes[2])*256 +
                             Ord(Bytes[3])*65536 + Ord(Bytes[4])*16777216;
      FileStream.ReadBuffer(Bytes, 6);
      Result := (Ord(Bytes[1]) = $50) and (Ord(Bytes[2]) = $45) and
                (Ord(Bytes[5]) = $64) and (Ord(Bytes[6]) = $86);
    finally
      FileStream.Free;
    end;
  except
    Result := False;
  end;
end;

function ValidateOBS: String;
var
  Root, Exe: String;
  MS, LS: Cardinal;
begin
  Root := AddBackslash(WizardDirValue);
  Exe := Root + 'bin\64bit\obs64.exe';
  Result := 'Select the installed OBS Studio folder containing bin\64bit\obs64.exe (x64, version 31.1 or later).';
  if not GetVersionNumbers(Exe, MS, LS) or (MS < $001F0001) or not IsAMD64(Exe) then Exit;
  if FileExists(Root + 'portable_mode') or FileExists(Root + 'portable_mode.txt') or
     FileExists(Root + 'obs_portable_mode') or FileExists(Root + 'obs_portable_mode.txt') then
  begin
    Result := 'This copy of OBS is portable. Use the Plate ZIP in that folder instead.';
    Exit;
  end;
  Major := MS shr 16;
  Result := '';
end;

function NextButtonClick(CurPageID: Integer): Boolean;
var
  Error: String;
begin
  Result := True;
  if CurPageID <> wpSelectDir then Exit;
  Error := ValidateOBS;
  Result := Error = '';
  if not Result then SuppressibleMsgBox(Error, mbError, MB_OK, IDOK);
end;

function PrepareToInstall(var NeedsRestart: Boolean): String;
begin
  Result := ValidateOBS;
end;
