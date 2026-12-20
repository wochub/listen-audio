#pragma once
#include <setupapi.h>
#include <newdev.h>
#include <cfgmgr32.h>
#include <shellapi.h>
#include <filesystem>

constexpr wchar_t fxHardware[] = L"Root\\FXVAD";

struct DeviceSet {
  HDEVINFO value;
  ~DeviceSet() { if (value != INVALID_HANDLE_VALUE) SetupDiDestroyDeviceInfoList(value); }
};

bool reuseDriver() {
  DeviceSet list{SetupDiGetClassDevsW(nullptr, L"ROOT", nullptr, DIGCF_ALLCLASSES | DIGCF_PRESENT)};
  if (list.value == INVALID_HANDLE_VALUE) check(HRESULT_FROM_WIN32(GetLastError()), "Find FxSound driver");
  for (DWORD i = 0;; i++) {
    SP_DEVINFO_DATA device{sizeof(device)};
    if (!SetupDiEnumDeviceInfo(list.value, i, &device)) {
      if (GetLastError() == ERROR_NO_MORE_ITEMS) return false;
      check(HRESULT_FROM_WIN32(GetLastError()), "Enumerate FxSound driver");
    }
    wchar_t ids[4096]{};
    DWORD type = 0;
    if (!SetupDiGetDeviceRegistryPropertyW(list.value, &device, SPDRP_HARDWAREID, &type,
        reinterpret_cast<BYTE*>(ids), sizeof(ids), nullptr) || type != REG_MULTI_SZ) continue;
    for (const wchar_t* id = ids; *id; id += wcslen(id) + 1) {
      if (_wcsicmp(id, fxHardware) != 0) continue;
      ULONG status = 0, problem = 0;
      const auto read = CM_Get_DevNode_Status(&status, &problem, device.DevInst, 0);
      if (read != CR_SUCCESS)
        check(HRESULT_FROM_WIN32(CM_MapCrToWin32Err(read, ERROR_GEN_FAILURE)), "Read the existing FxSound driver status");
      if (problem == CM_PROB_DISABLED) {
        const auto enable = CM_Enable_DevNode(device.DevInst, 0);
        if (enable != CR_SUCCESS)
          check(HRESULT_FROM_WIN32(CM_MapCrToWin32Err(enable, ERROR_GEN_FAILURE)), "Enable the existing FxSound driver");
      }
      if (problem && problem != CM_PROB_DISABLED)
        check(MAKE_HRESULT(SEVERITY_ERROR, FACILITY_CONFIGURATION, problem), "Windows Device Manager reports an FxSound driver problem");
      return true;
    }
  }
}

int installDriver(const std::filesystem::path& inf) {
  HANDLE lock = CreateMutexW(nullptr, TRUE, L"Global\\ListenFxSoundDriverSetup");
  if (!lock) check(HRESULT_FROM_WIN32(GetLastError()), "Lock FxSound driver setup");
  if (GetLastError() == ERROR_ALREADY_EXISTS)
    check(HRESULT_FROM_WIN32(ERROR_BUSY), "FxSound driver setup is already running");
  if (reuseDriver()) return 0;
  GUID guid{};
  wchar_t name[MAX_CLASS_NAME_LEN]{};
  if (!SetupDiGetINFClassW(inf.c_str(), &guid, name, MAX_CLASS_NAME_LEN, nullptr))
    check(HRESULT_FROM_WIN32(GetLastError()), "Read FxSound driver package");
  if (!SetupCopyOEMInfW(inf.c_str(), nullptr, SPOST_PATH, 0, nullptr, 0, nullptr, nullptr))
    check(HRESULT_FROM_WIN32(GetLastError()), "Stage signed FxSound driver");
  DeviceSet list{SetupDiCreateDeviceInfoList(&guid, nullptr)};
  if (list.value == INVALID_HANDLE_VALUE) check(HRESULT_FROM_WIN32(GetLastError()), "Create FxSound device list");
  SP_DEVINFO_DATA device{sizeof(device)};
  if (!SetupDiCreateDeviceInfoW(list.value, name, &guid, nullptr, nullptr, DICD_GENERATE_ID, &device))
    check(HRESULT_FROM_WIN32(GetLastError()), "Create FxSound virtual device");
  constexpr wchar_t ids[] = L"Root\\FXVAD\0";
  if (!SetupDiSetDeviceRegistryPropertyW(list.value, &device, SPDRP_HARDWAREID,
      reinterpret_cast<const BYTE*>(ids), sizeof(ids)))
    check(HRESULT_FROM_WIN32(GetLastError()), "Set FxSound hardware ID");
  if (!SetupDiCallClassInstaller(DIF_REGISTERDEVICE, list.value, &device))
    check(HRESULT_FROM_WIN32(GetLastError()), "Register FxSound virtual device");
  BOOL reboot = FALSE;
  if (!UpdateDriverForPlugAndPlayDevicesW(nullptr, fxHardware, inf.c_str(), INSTALLFLAG_NONINTERACTIVE, &reboot)) {
    DWORD error = GetLastError();
    SetupDiCallClassInstaller(DIF_REMOVE, list.value, &device);
    check(HRESULT_FROM_WIN32(error), "Install signed FxSound driver");
  }
  return reboot ? 3010 : 0;
}

int requestDriverSetup(const wchar_t* executable) {
  SHELLEXECUTEINFOW info{sizeof(info)};
  info.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
  info.lpVerb = L"runas";
  info.lpFile = executable;
  info.lpParameters = L"--setup-driver-admin";
  info.nShow = SW_HIDE;
  if (!ShellExecuteExW(&info)) {
    const auto error = GetLastError();
    if (error == ERROR_CANCELLED) return ERROR_CANCELLED;
    check(HRESULT_FROM_WIN32(error), "Request administrator approval for FxSound setup");
  }
  if (!info.hProcess)
    check(HRESULT_FROM_WIN32(ERROR_INVALID_HANDLE), "Open the FxSound driver setup process");
  DWORD result = 0;
  const bool complete = WaitForSingleObject(info.hProcess, INFINITE) == WAIT_OBJECT_0 && GetExitCodeProcess(info.hProcess, &result);
  const DWORD error = complete ? ERROR_SUCCESS : GetLastError();
  CloseHandle(info.hProcess);
  if (!complete)
    check(HRESULT_FROM_WIN32(error ? error : ERROR_GEN_FAILURE), "Read the FxSound driver setup result");
  return static_cast<int>(result);
}
