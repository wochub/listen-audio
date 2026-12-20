#define NOMINMAX
#define NTDDI_VERSION 0x0A00000B
#include <windows.h>
#include <roapi.h>
#include <winstring.h>
#include <inspectable.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <audioclientactivationparams.h>
#include <audiopolicy.h>
#include <avrt.h>
#include <functiondiscoverykeys_devpkey.h>
#include <tlhelp32.h>
#include <wrl/client.h>
#include <wrl.h>
#include <atomic>
#include <thread>
#include <iostream>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <string_view>
#include <vector>
#include <map>
#include <cmath>
#include <algorithm>
#include "DfxDsp.h"
#include "audioBuffer.h"
#include "analyzer.h"
#include "PolicyConfig.h"

using Microsoft::WRL::ComPtr;

struct __declspec(uuid("ab3d4648-e242-459f-b02f-541c70306324")) AppPolicy : IInspectable {
  virtual HRESULT STDMETHODCALLTYPE slot0() = 0;
  virtual HRESULT STDMETHODCALLTYPE slot1() = 0;
  virtual HRESULT STDMETHODCALLTYPE slot2() = 0;
  virtual HRESULT STDMETHODCALLTYPE slot3() = 0;
  virtual HRESULT STDMETHODCALLTYPE slot4() = 0;
  virtual HRESULT STDMETHODCALLTYPE slot5() = 0;
  virtual HRESULT STDMETHODCALLTYPE slot6() = 0;
  virtual HRESULT STDMETHODCALLTYPE slot7() = 0;
  virtual HRESULT STDMETHODCALLTYPE slot8() = 0;
  virtual HRESULT STDMETHODCALLTYPE slot9() = 0;
  virtual HRESULT STDMETHODCALLTYPE slot10() = 0;
  virtual HRESULT STDMETHODCALLTYPE slot11() = 0;
  virtual HRESULT STDMETHODCALLTYPE slot12() = 0;
  virtual HRESULT STDMETHODCALLTYPE slot13() = 0;
  virtual HRESULT STDMETHODCALLTYPE slot14() = 0;
  virtual HRESULT STDMETHODCALLTYPE slot15() = 0;
  virtual HRESULT STDMETHODCALLTYPE slot16() = 0;
  virtual HRESULT STDMETHODCALLTYPE slot17() = 0;
  virtual HRESULT STDMETHODCALLTYPE slot18() = 0;
  virtual HRESULT STDMETHODCALLTYPE set(UINT32, EDataFlow, ERole, HSTRING) = 0;
  virtual HRESULT STDMETHODCALLTYPE get(UINT32, EDataFlow, ERole, HSTRING*) = 0;
  virtual HRESULT STDMETHODCALLTYPE clear() = 0;
};

std::atomic<bool> running{true};
std::atomic<bool> processing{true};
std::atomic<bool> resetPreset{false};
std::atomic<unsigned> gainFlags{0}, effectFlags{0};
std::atomic<float> gainValues[10], effectValues[5];

struct AudioError : std::runtime_error {
  HRESULT result;
  AudioError(HRESULT result, const std::string& message) : std::runtime_error(message), result(result) {}
};

void check(HRESULT result, const char* operation) {
  if (FAILED(result)) {
    std::ostringstream text;
    text << operation << " (0x" << std::hex << static_cast<unsigned long>(result) << ")";
    throw AudioError(result, text.str());
  }
}

#include "driver.h"

std::string utf8(const std::wstring& value) {
  int size = WideCharToMultiByte(CP_UTF8, 0, value.data(), static_cast<int>(value.size()), nullptr, 0, nullptr, nullptr);
  std::string result(size, 0);
  WideCharToMultiByte(CP_UTF8, 0, value.data(), static_cast<int>(value.size()), result.data(), size, nullptr, nullptr);
  return result;
}

std::string json(const std::wstring& value) {
  std::string result = "\"";
  for (unsigned char c : utf8(value)) {
    if (c == '"' || c == '\\') result += '\\';
    if (c >= 32) result += c;
  }
  return result + "\"";
}

std::wstring deviceId(IMMDevice* device) {
  LPWSTR value = nullptr;
  check(device->GetId(&value), "Read audio device ID");
  std::wstring result(value);
  CoTaskMemFree(value);
  return result;
}

std::wstring deviceName(IMMDevice* device) {
  ComPtr<IPropertyStore> store;
  check(device->OpenPropertyStore(STGM_READ, &store), "Read audio device");
  PROPVARIANT value;
  PropVariantInit(&value);
  check(store->GetValue(PKEY_Device_FriendlyName, &value), "Read audio device name");
  std::wstring result = value.vt == VT_LPWSTR ? value.pwszVal : L"Audio output";
  PropVariantClear(&value);
  return result;
}

bool isFx(const std::wstring& name) {
  std::wstring lower(name);
  std::transform(lower.begin(), lower.end(), lower.begin(), towlower);
  return lower.find(L"fxsound") != std::wstring::npos || lower.find(L"dfx") != std::wstring::npos;
}

void keepPhysicalDefault(IMMDeviceEnumerator* devices, IMMDevice* output) {
  for (int i = 0; i < 3; i++) {
    auto role = static_cast<ERole>(i);
    ComPtr<IMMDevice> current;
    if (FAILED(devices->GetDefaultAudioEndpoint(eRender, role, &current))) continue;
    if (!isFx(deviceName(current.Get()))) continue;
    ComPtr<IPolicyConfigVista> policy;
    check(CoCreateInstance(__uuidof(CPolicyConfigVistaClient), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&policy)), "Open Windows default audio settings");
    check(policy->SetDefaultEndpoint(deviceId(output).c_str(), role), "Restore physical Windows audio output");
  }
}

void stopStandaloneFxSound() {
  HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
  if (snapshot == INVALID_HANDLE_VALUE) throw std::runtime_error("Cannot inspect FxSound processes");
  PROCESSENTRY32W entry{sizeof(entry)};
  bool stopped = true;
  if (Process32FirstW(snapshot, &entry)) do {
    if (_wcsicmp(entry.szExeFile, L"FxSound.exe") != 0) continue;
    HANDLE process = OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, entry.th32ProcessID);
    if (!process) { if (GetLastError() != ERROR_INVALID_PARAMETER) stopped = false; continue; }
    if (WaitForSingleObject(process, 0) == WAIT_TIMEOUT &&
        (!TerminateProcess(process, 0) || WaitForSingleObject(process, 2000) != WAIT_OBJECT_0)) stopped = false;
    CloseHandle(process);
  } while (Process32NextW(snapshot, &entry));
  CloseHandle(snapshot);
  if (!stopped) throw std::runtime_error("Standalone FxSound could not be stopped. Close FxSound and retry.");
}

std::vector<DWORD> spotify() {
  std::vector<DWORD> result;
  HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
  if (snapshot == INVALID_HANDLE_VALUE) throw std::runtime_error("Cannot enumerate Spotify processes");
  PROCESSENTRY32W entry{sizeof(entry)};
  if (Process32FirstW(snapshot, &entry)) do {
    if (_wcsicmp(entry.szExeFile, L"Spotify.exe") == 0) result.push_back(entry.th32ProcessID);
  } while (Process32NextW(snapshot, &entry));
  CloseHandle(snapshot);
  return result;
}

DWORD spotifyRoot() {
  const auto pids = spotify();
  HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
  if (snapshot == INVALID_HANDLE_VALUE) throw std::runtime_error("Cannot find the Spotify process tree");
  PROCESSENTRY32W entry{sizeof(entry)};
  DWORD root = 0;
  if (Process32FirstW(snapshot, &entry)) do {
    if (std::find(pids.begin(), pids.end(), entry.th32ProcessID) != pids.end() && std::find(pids.begin(), pids.end(), entry.th32ParentProcessID) == pids.end()) { root = entry.th32ProcessID; break; }
  } while (Process32NextW(snapshot, &entry));
  CloseHandle(snapshot);
  return root;
}

class CaptureActivation : public Microsoft::WRL::RuntimeClass<Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>, Microsoft::WRL::FtmBase, IActivateAudioInterfaceCompletionHandler> {
public:
  HANDLE completed = CreateEventW(nullptr, FALSE, FALSE, nullptr);
  HRESULT result = E_PENDING;
  ComPtr<IAudioClient> client;
  ~CaptureActivation() { CloseHandle(completed); }
  HRESULT STDMETHODCALLTYPE ActivateCompleted(IActivateAudioInterfaceAsyncOperation* operation) override {
    ComPtr<IUnknown> audio;
    HRESULT activation;
    result = operation->GetActivateResult(&activation, &audio);
    if (SUCCEEDED(result)) result = activation;
    if (SUCCEEDED(result)) result = audio.As(&client);
    SetEvent(completed);
    return S_OK;
  }
};

ComPtr<IAudioClient> captureSpotify(DWORD pid) {
  AUDIOCLIENT_ACTIVATION_PARAMS parameters{};
  parameters.ActivationType = AUDIOCLIENT_ACTIVATION_TYPE_PROCESS_LOOPBACK;
  parameters.ProcessLoopbackParams.TargetProcessId = pid;
  parameters.ProcessLoopbackParams.ProcessLoopbackMode = PROCESS_LOOPBACK_MODE_INCLUDE_TARGET_PROCESS_TREE;
  PROPVARIANT activation{};
  activation.vt = VT_BLOB;
  activation.blob.cbSize = sizeof(parameters);
  activation.blob.pBlobData = reinterpret_cast<BYTE*>(&parameters);
  auto completion = Microsoft::WRL::Make<CaptureActivation>();
  if (!completion || !completion->completed) throw std::runtime_error("Cannot initialize Spotify audio capture");
  ComPtr<IActivateAudioInterfaceAsyncOperation> operation;
  check(ActivateAudioInterfaceAsync(VIRTUAL_AUDIO_DEVICE_PROCESS_LOOPBACK, __uuidof(IAudioClient), &activation, completion.Get(), &operation), "Activate Spotify-only audio capture");
  if (WaitForSingleObject(completion->completed, 15000) != WAIT_OBJECT_0) throw std::runtime_error("Spotify-only audio capture timed out");
  check(completion->result, "Windows process audio capture is unavailable");
  return completion->client;
}

struct Routing {
  ComPtr<AppPolicy> policy;
  std::wstring journal;
  std::wstring destination;
  std::map<DWORD, std::vector<std::wstring>> saved;

  Routing(const std::wstring& file) : journal(file) {
    HSTRING name;
    const wchar_t* type = L"Windows.Media.Internal.AudioPolicyConfig";
    check(WindowsCreateString(type, static_cast<UINT32>(wcslen(type)), &name), "Create audio policy string");
    HRESULT result = RoGetActivationFactory(name, __uuidof(AppPolicy), &policy);
    WindowsDeleteString(name);
    check(result, "Windows per-app audio routing is unavailable");
  }

  std::wstring get(DWORD pid, ERole role) {
    HSTRING value = nullptr;
    HRESULT status = policy->get(pid, eRender, role, &value);
    if (status == HRESULT_FROM_WIN32(ERROR_NOT_FOUND)) return L"";
    check(status, "Read Spotify audio route");
    UINT32 size = 0;
    const wchar_t* text = WindowsGetStringRawBuffer(value, &size);
    std::wstring result(text ? text : L"", size);
    WindowsDeleteString(value);
    return result;
  }

  void set(DWORD pid, ERole role, const std::wstring& value) {
    HSTRING text = nullptr;
    if (!value.empty()) check(WindowsCreateString(value.c_str(), static_cast<UINT32>(value.size()), &text), "Create Spotify audio route");
    HRESULT result = policy->set(pid, eRender, role, text);
    WindowsDeleteString(text);
    check(result, "Set Spotify audio route");
  }

  void write() {
    std::wofstream file(journal + L".tmp", std::ios::trunc);
    if (!file) throw std::runtime_error("Cannot save original Spotify audio routing");
    for (const auto& [pid, values] : saved) file << pid << L' ' << std::quoted(destination) << L' ' << std::quoted(values[0]) << L' ' << std::quoted(values[1]) << L'\n';
    file.flush();
    if (!file) throw std::runtime_error("Cannot write original Spotify audio routing");
    file.close();
    if (!MoveFileExW((journal + L".tmp").c_str(), journal.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) throw std::runtime_error("Cannot commit Spotify audio routing backup");
  }

  bool available(DWORD pid) {
    HSTRING value = nullptr;
    HRESULT result = policy->get(pid, eRender, eConsole, &value);
    WindowsDeleteString(value);
    if (result == E_INVALIDARG || result == HRESULT_FROM_WIN32(ERROR_NOT_FOUND)) return false;
    check(result, "Inspect Spotify audio route");
    return true;
  }

  void recover() {
    std::wifstream file(journal);
    DWORD pid;
    std::wstring target, console, multimedia;
    const auto pids = spotify();
    if (pids.empty()) return;
    bool success = true;
    while (file >> pid >> std::quoted(target) >> std::quoted(console) >> std::quoted(multimedia)) {
      for (DWORD active : pids) {
        if (!available(active)) continue;
        for (int role = 0; role < 2; role++) {
          try {
            const auto& original = role == 0 ? console : multimedia;
            if (get(active, static_cast<ERole>(role)) == target) set(active, static_cast<ERole>(role), original == target ? L"" : original);
          }
          catch (const std::exception& error) { std::cerr << error.what() << std::endl; success = false; }
        }
      }
    }
    file.close();
    if (success) DeleteFileW(journal.c_str());
    else throw std::runtime_error("Could not restore Spotify's previous audio route");
  }

  void update(const std::wstring& endpoint) {
    destination = L"\\\\?\\SWD#MMDEVAPI#" + endpoint + L"#{e6327cad-dcec-4949-ae8a-991e976a79d2}";
    for (DWORD pid : spotify()) {
      if (!available(pid)) continue;
      auto console = get(pid, eConsole);
      auto multimedia = get(pid, eMultimedia);
      if (!saved.count(pid)) {
        saved[pid] = {console == destination ? L"" : console, multimedia == destination ? L"" : multimedia};
        write();
      }
      if (console != destination) set(pid, eConsole, destination);
      if (multimedia != destination) set(pid, eMultimedia, destination);
      if (get(pid, eConsole) != destination || get(pid, eMultimedia) != destination) throw std::runtime_error("Windows did not retain Spotify's audio route");
    }
  }

  void restore() {
    if (saved.empty()) return;
    recover();
    saved.clear();
  }
};

struct Format {
  WAVEFORMATEX* value = nullptr;
  ~Format() { CoTaskMemFree(value); }
};

struct AudioScheduling {
  HANDLE events[2] = { CreateEventW(nullptr, FALSE, FALSE, nullptr), CreateEventW(nullptr, FALSE, FALSE, nullptr) };
  HANDLE priority = nullptr;
  DWORD task = 0;
  AudioScheduling() {
    if (!events[0] || !events[1]) {
      for (HANDLE event : events) if (event) CloseHandle(event);
      throw std::runtime_error("Cannot create audio buffer events");
    }
    priority = AvSetMmThreadCharacteristicsW(L"Audio", &task);
    if (priority) AvSetMmThreadPriority(priority, AVRT_PRIORITY_HIGH);
  }
  ~AudioScheduling() {
    if (priority) AvRevertMmThreadCharacteristics(priority);
    for (HANDLE event : events) CloseHandle(event);
  }
};

struct AudioTelemetry {
  std::atomic<float> frequencies[10]{}, gains[10]{}, effects[5]{};
  std::atomic<unsigned long long> dropped{0}, underruns{0}, renderUnderruns{0}, discontinuities{0};
  std::atomic<unsigned> queuedMs{0}, paddingMs{0}, routed{0};
  std::atomic<bool> presetChanged{false};
};

void reserveOutput(IMMDevice* device, Routing& routing) {
  ComPtr<IAudioSessionManager2> manager;
  check(device->Activate(__uuidof(IAudioSessionManager2), CLSCTX_ALL, nullptr, &manager), "Inspect FxSound audio sessions");
  ComPtr<IAudioSessionEnumerator> sessions;
  check(manager->GetSessionEnumerator(&sessions), "Enumerate FxSound audio sessions");
  int count = 0;
  check(sessions->GetCount(&count), "Count FxSound audio sessions");
  const auto pids = spotify();
  for (int i = 0; i < count; i++) {
    ComPtr<IAudioSessionControl> session;
    check(sessions->GetSession(i, &session), "Inspect FxSound session");
    AudioSessionState state;
    check(session->GetState(&state), "Read FxSound session state");
    if (state != AudioSessionStateActive) continue;
    ComPtr<IAudioSessionControl2> detail;
    check(session.As(&detail), "Read FxSound session process");
    DWORD pid = 0;
    check(detail->GetProcessId(&pid), "Read FxSound session PID");
    if (!pid || pid == GetCurrentProcessId() || std::find(pids.begin(), pids.end(), pid) != pids.end()) continue;
    for (int i = 0; i < 3; i++) {
      auto role = static_cast<ERole>(i);
      try {
        if (routing.get(pid, role) == routing.destination) routing.set(pid, role, L"");
      } catch (const std::exception& error) {
        std::cerr << error.what() << std::endl;
      }
    }
  }
}

void loadPreset(DfxDsp& dsp, const std::wstring& preset) {
  if (dsp.loadPreset(preset) != 0) throw std::runtime_error("Cannot load the DJgpt FxSound preset");
  std::wifstream file(preset);
  std::wstring line;
  int band = 0;
  while (std::getline(file, line)) {
    if (line.find(L": CF") == std::wstring::npos) continue;
    float frequency = std::stof(line);
    if (!std::isfinite(frequency) || frequency < 20 || frequency > 20000 || band >= 10) throw std::runtime_error("Invalid DJgpt band frequency");
    dsp.setEqBandFrequency(band, frequency);
    if (std::abs(dsp.getEqBandFrequency(band) - frequency) > 0.1f) throw std::runtime_error("FxSound did not retain the original DJgpt frequencies");
    band++;
  }
  if (band != 10) throw std::runtime_error("DJgpt requires ten equalizer bands");
}

void runAudio(IMMDeviceEnumerator* devices, IMMDevice* input, IMMDevice* output, const std::wstring& preset, Routing& routing) {
  DWORD sourcePid = 0;
  while (running && !(sourcePid = spotifyRoot())) {
    std::cout << "{\"type\":\"audio\",\"active\":false,\"processing\":true,\"routed\":0,\"bands\":[0,0,0,0,0,0,0,0,0,0]}" << std::endl;
    Sleep(1000);
  }
  if (!running) return;
  routing.recover();
  auto dsp = std::make_unique<DfxDsp>();
  dsp->setNumBands(10);
  for (int i = 0; i < 10; i++) dsp->setEqBandBoostCut(i, 0);
  dsp->setMasterGain(0); dsp->setBalance(0); dsp->setNormalization(0); dsp->setVolumeLeveling(0); dsp->setFilterQ(1);
  loadPreset(*dsp, preset);
  AudioTelemetry telemetry;
  Analyzer analyzer;
  auto reportPreset = [&] {
    for (int i = 0; i < 10; i++) { telemetry.frequencies[i] = dsp->getEqBandFrequency(i); telemetry.gains[i] = dsp->getEqBandBoostCut(i); }
    for (int i = 0; i < 5; i++) telemetry.effects[i] = dsp->getEffectValue(static_cast<DfxDsp::Effect>(i)) * 10;
    telemetry.presetChanged = true;
  };
  reportPreset();
  ComPtr<IAudioClient> capture = captureSpotify(sourcePid), render;
  check(output->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, &render), "Open headphones output");
  Format format;
  format.value = static_cast<WAVEFORMATEX*>(CoTaskMemAlloc(sizeof(WAVEFORMATEX)));
  if (!format.value) throw std::bad_alloc();
  *format.value = {WAVE_FORMAT_IEEE_FLOAT, 2, 48000, 384000, 8, 32, 0};
  bool floating = format.value->wFormatTag == WAVE_FORMAT_IEEE_FLOAT || (format.value->wFormatTag == WAVE_FORMAT_EXTENSIBLE && reinterpret_cast<WAVEFORMATEXTENSIBLE*>(format.value)->SubFormat == KSDATAFORMAT_SUBTYPE_IEEE_FLOAT);
  if (!floating || format.value->wBitsPerSample != 32 || format.value->nChannels != 2) throw std::runtime_error("FxSound requires stereo 32-bit float shared audio");
  const UINT32 rate = format.value->nSamplesPerSec;
  if (dsp->setSignalFormat(32, 2, rate, 32) != 0) throw std::runtime_error("Cannot configure the FxSound DSP engine");
  dsp->powerOn(true);
  check(capture->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_LOOPBACK | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_EVENTCALLBACK, 600000, 0, format.value, nullptr), "Start Spotify-only loopback");
  check(render->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY | AUDCLNT_STREAMFLAGS_EVENTCALLBACK, 600000, 0, format.value, nullptr), "Start headphones stream");
  ComPtr<IAudioCaptureClient> source;
  ComPtr<IAudioRenderClient> sink;
  check(capture->GetService(__uuidof(IAudioCaptureClient), &source), "Open loopback capture");
  check(render->GetService(__uuidof(IAudioRenderClient), &sink), "Open audio renderer");
  UINT32 capacity;
  check(render->GetBufferSize(&capacity), "Read output buffer size");
  REFERENCE_TIME period, minimum;
  check(render->GetDevicePeriod(&period, &minimum), "Read headphones timing");
  const UINT32 renderTarget = std::min(capacity, std::max(rate / 20, static_cast<UINT32>(period * rate / 10000000 * 4)));
  AudioBuffer buffer(rate, renderTarget);
  std::vector<float> block(rate * 2, 0);
  std::vector<float> processed(rate * 2, 0);
  AudioScheduling scheduling;
  check(capture->SetEventHandle(scheduling.events[0]), "Set Spotify capture event");
  check(render->SetEventHandle(scheduling.events[1]), "Set headphones render event");
  try { routing.update(deviceId(input)); reserveOutput(input, routing); }
  catch (...) { try { routing.restore(); } catch (...) {} throw; }
  telemetry.routed = static_cast<unsigned>(routing.saved.size());
  std::atomic<bool> monitoring{true}, restart{false};
  std::exception_ptr monitorError;
  std::thread monitor([&] {
    const HRESULT initialized = RoInitialize(RO_INIT_MULTITHREADED);
    try {
      check(initialized, "Initialize audio routing monitor");
      ULONGLONG routeAt = GetTickCount64();
      while (monitoring && running) {
        const auto now = GetTickCount64();
        if (now - routeAt >= 2000) {
          if (spotifyRoot() != sourcePid) { restart = true; break; }
          stopStandaloneFxSound();
          keepPhysicalDefault(devices, output);
          routing.update(deviceId(input));
          reserveOutput(input, routing);
          telemetry.routed = static_cast<unsigned>(routing.saved.size());
          routeAt = now;
        }
        Sleep(20);
      }
    } catch (...) { monitorError = std::current_exception(); restart = true; }
    if (SUCCEEDED(initialized)) RoUninitialize();
  });
  std::thread reporter([&] {
      ULONGLONG lastFrame = GetTickCount64();
      while (monitoring && running) {
        if (analyzer.read(rate)) lastFrame = GetTickCount64();
        if (telemetry.presetChanged.exchange(false)) {
          std::cout << "{\"type\":\"preset\",\"bands\":[";
          for (int i = 0; i < 10; i++) std::cout << (i ? "," : "") << "{\"frequency\":" << telemetry.frequencies[i].load() << ",\"gain\":" << telemetry.gains[i].load() << "}";
          std::cout << "],\"effects\":[";
          for (int i = 0; i < 5; i++) std::cout << (i ? "," : "") << telemetry.effects[i].load();
          std::cout << "]}" << std::endl;
        }
        std::cout << "{\"type\":\"audio\",\"active\":true,\"capture\":\"spotify-process-tree\",\"pid\":" << sourcePid << ",\"processing\":" << (processing ? "true" : "false") << ",\"sampleRate\":" << rate << ",\"queuedMs\":" << telemetry.queuedMs << ",\"paddingMs\":" << telemetry.paddingMs << ",\"dropped\":" << telemetry.dropped << ",\"underruns\":" << telemetry.underruns << ",\"renderUnderruns\":" << telemetry.renderUnderruns << ",\"discontinuities\":" << telemetry.discontinuities << ",\"eventDriven\":true,\"mmcss\":" << (scheduling.priority ? "true" : "false") << ",\"routed\":" << telemetry.routed << ",\"bands\":[";
        for (unsigned i = 0; i < 10; i++) {
          float value = 0;
          for (unsigned j = i * Analyzer::count / 10; j < (i + 1) * Analyzer::count / 10; j++) value = std::max(value, analyzer.bands[j]);
          std::cout << (i ? "," : "") << value;
        }
        std::cout << "],\"visualizer\":{\"bands\":[";
        for (unsigned i = 0; i < analyzer.bands.size(); i++) std::cout << (i ? "," : "") << analyzer.bands[i];
        std::cout << "],\"waveform\":[";
        for (unsigned i = 0; i < analyzer.waveform.size(); i++) std::cout << (i ? "," : "") << analyzer.waveform[i];
        std::cout << "],\"rms\":" << analyzer.rms << ",\"peak\":" << analyzer.peak << ",\"ageMs\":" << GetTickCount64() - lastFrame << "}}" << std::endl;
        Sleep(16);
      }
  });
  try {
    check(capture->Start(), "Start capture");
    check(render->Start(), "Start render");
    ULONGLONG reportAt = 0;
    bool power = true;
    while (running && !restart) {
      if (WaitForMultipleObjects(2, scheduling.events, FALSE, 50) == WAIT_FAILED) throw std::runtime_error("Audio buffer event wait failed");
      if (resetPreset.exchange(false)) { loadPreset(*dsp, preset); dsp->powerOn(power); reportPreset(); }
      if (power != processing.load()) { power = processing.load(); dsp->powerOn(power); }
      unsigned gains = gainFlags.exchange(0), effects = effectFlags.exchange(0);
      for (int i = 0; i < 10; i++) if (gains & (1u << i)) dsp->setEqBandBoostCut(i, gainValues[i]);
      for (int i = 0; i < 5; i++) if (effects & (1u << i)) dsp->setEffectValue(static_cast<DfxDsp::Effect>(i), effectValues[i]);
      UINT32 packets;
      check(source->GetNextPacketSize(&packets), "Read capture packet size");
      while (packets) {
        BYTE* data;
        UINT32 count;
        DWORD flags;
        check(source->GetBuffer(&data, &count, &flags, nullptr, nullptr), "Read captured audio");
        if (count > rate) { source->ReleaseBuffer(count); throw std::runtime_error("Oversized audio packet"); }
        if ((flags & AUDCLNT_BUFFERFLAGS_DATA_DISCONTINUITY) && buffer.primed) telemetry.discontinuities++;
        if (flags & AUDCLNT_BUFFERFLAGS_SILENT) std::fill(block.begin(), block.begin() + count * 2, 0.0f);
        else std::copy(reinterpret_cast<float*>(data), reinterpret_cast<float*>(data) + count * 2, block.begin());
        check(source->ReleaseBuffer(count), "Release capture packet");
        if (dsp->processAudio(reinterpret_cast<short*>(block.data()), reinterpret_cast<short*>(processed.data()), count, 0) != 0) throw std::runtime_error("FxSound audio processing failed");
        buffer.push(processed.data(), count);
        check(source->GetNextPacketSize(&packets), "Read next capture packet");
      }
      UINT32 padding;
      check(render->GetCurrentPadding(&padding), "Read output position");
      if (padding == 0 && buffer.primed) telemetry.renderUnderruns++;
      UINT32 available = padding < renderTarget ? renderTarget - padding : 0;
      if (available) {
        BYTE* outputData;
        check(sink->GetBuffer(available, &outputData), "Write headphones audio");
        buffer.read(reinterpret_cast<float*>(outputData), available, padding);
        analyzer.push(reinterpret_cast<float*>(outputData), available);
        check(sink->ReleaseBuffer(available, 0), "Release headphones buffer");
      }
      const auto now = GetTickCount64();
      if (now - reportAt > 65) {
        telemetry.queuedMs = static_cast<unsigned>(buffer.queued() * 1000 / rate);
        telemetry.paddingMs = (padding + available) * 1000 / rate;
        telemetry.underruns = buffer.underruns;
        telemetry.dropped = buffer.dropped;
        reportAt = now;
      }
    }
  } catch (...) {
    monitoring = false;
    monitor.join();
    reporter.join();
    try { routing.restore(); } catch (const std::exception& error) { std::cerr << error.what() << std::endl; }
    capture->Stop();
    render->Stop();
    throw;
  }
  monitoring = false;
  monitor.join();
  reporter.join();
  routing.restore();
  capture->Stop();
  render->Stop();
  if (monitorError) std::rethrow_exception(monitorError);
}

int wmain(int argc, wchar_t** argv) {
  const bool setup = argc == 2 && std::wstring_view(argv[1]) == L"--setup-driver";
  const bool setupAdmin = argc == 2 && std::wstring_view(argv[1]) == L"--setup-driver-admin";
  try {
    if (setup || setupAdmin) {
      USHORT process = 0, machine = 0;
      if (!IsWow64Process2(GetCurrentProcess(), &process, &machine))
        check(HRESULT_FROM_WIN32(GetLastError()), "Read Windows processor architecture");
      if (machine != IMAGE_FILE_MACHINE_AMD64)
        check(HRESULT_FROM_WIN32(ERROR_EXE_MACHINE_TYPE_MISMATCH), "This driver package requires an Intel or AMD 64-bit PC");
      wchar_t module[32768]{};
      DWORD size = GetModuleFileNameW(nullptr, module, ARRAYSIZE(module));
      if (!size || size >= ARRAYSIZE(module))
        check(HRESULT_FROM_WIN32(GetLastError()), "Locate FxSound driver setup");
      if (setup) return requestDriverSetup(module);
      return installDriver(std::filesystem::path(module).parent_path() / L"driver" / L"fxvad.inf");
    }
    check(RoInitialize(RO_INIT_MULTITHREADED), "Initialize Windows audio");
    ComPtr<IMMDeviceEnumerator> devices;
    check(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&devices)), "Enumerate audio outputs");
    ComPtr<IMMDeviceCollection> list;
    check(devices->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &list), "List audio outputs");
    ComPtr<IMMDevice> defaultDevice;
    HRESULT defaultResult = devices->GetDefaultAudioEndpoint(eRender, eMultimedia, &defaultDevice);
    if (defaultResult != HRESULT_FROM_WIN32(ERROR_NOT_FOUND)) check(defaultResult, "Read default output");
    ComPtr<IMMDevice> input, output;
    UINT count;
    check(list->GetCount(&count), "Count audio outputs");
    std::cout << "{\"type\":\"devices\",\"default\":" << json(defaultDevice ? deviceId(defaultDevice.Get()) : L"") << ",\"outputs\":[";
    for (UINT i = 0; i < count; i++) {
      ComPtr<IMMDevice> device;
      check(list->Item(i, &device), "Read audio output");
      auto name = deviceName(device.Get());
      auto id = deviceId(device.Get());
      if (isFx(name)) input = device;
      if (argc > 3 && id == argv[3] && !isFx(name)) output = device;
      std::cout << (i ? "," : "") << "{\"id\":" << json(id) << ",\"name\":" << json(name) << ",\"fx\":" << (isFx(name) ? "true" : "false") << "}";
    }
    std::cout << "]}" << std::endl;
    if (argc > 1 && std::wstring(argv[1]) == L"--routes") {
      Routing routing(L"");
      std::cout << "{\"type\":\"routes\",\"routes\":[";
      bool first = true;
      for (DWORD pid : spotify()) {
        if (!routing.available(pid)) continue;
        std::cout << (first ? "" : ",") << "{\"pid\":" << pid << ",\"console\":" << json(routing.get(pid, eConsole)) << ",\"multimedia\":" << json(routing.get(pid, eMultimedia)) << "}";
        first = false;
      }
      std::cout << "]}" << std::endl;
      return 0;
    }
    if (argc < 2 || std::wstring(argv[1]) == L"--inspect") return 0;
    if (argc < 5) throw std::runtime_error("Missing audio engine arguments");
    HANDLE engine = CreateMutexW(nullptr, FALSE, L"Local\\ListenAudioEngine");
    if (!engine) throw std::runtime_error("Cannot acquire Listen audio engine lock");
    DWORD lock = WaitForSingleObject(engine, 0);
    if (lock != WAIT_OBJECT_0 && lock != WAIT_ABANDONED) throw std::runtime_error("Another Listen audio engine is already running.");
    Routing routing(argv[4]);
    routing.recover();
    if (std::wstring(argv[1]) == L"--recover") return 0;
    if (!input) throw std::runtime_error("Install or enable the FxSound virtual audio driver, then retry.");
    if (!output) throw std::runtime_error("The selected physical audio output is unavailable");
    stopStandaloneFxSound();
    keepPhysicalDefault(devices.Get(), output.Get());
    std::thread commands([] {
      std::string command;
      while (std::getline(std::cin, command)) {
        if (command == "stop" || command == "quit") break;
        if (command == "bypass") processing = false;
        if (command == "process") processing = true;
        if (command == "power 0") processing = false;
        if (command == "power 1") processing = true;
        if (command == "reset") resetPreset = true;
        std::istringstream line(command);
        std::string action;
        int index;
        float value;
        if (line >> action >> index >> value && std::isfinite(value)) {
          if (action == "gain" && index >= 0 && index < 10 && value >= -12 && value <= 12) { gainValues[index] = value; gainFlags.fetch_or(1u << index); }
          if (action == "effect" && index >= 0 && index < 5 && value >= 0 && value <= 10) { effectValues[index] = value; effectFlags.fetch_or(1u << index); }
        }
      }
      running = false;
    });
    commands.detach();
    while (running) runAudio(devices.Get(), input.Get(), output.Get(), argv[2], routing);
    return 0;
  } catch (const std::exception& error) {
    std::wstring message;
    for (const char* c = error.what(); *c; c++) message += static_cast<unsigned char>(*c);
    std::cout << "{\"type\":\"error\",\"error\":" << json(message) << "}" << std::endl;
    const auto* native = dynamic_cast<const AudioError*>(&error);
    return (setup || setupAdmin) && native ? static_cast<int>(native->result) : 1;
  }
}
