#include <windows.h>
#include <d3d12.h>
#include <winrt/Windows.ApplicationModel.h>
#include <winrt/Windows.ApplicationModel.Activation.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Media.h>
#include <winrt/Windows.Media.Control.h>
#include <winrt/Windows.Media.Core.h>
#include <winrt/Windows.Media.Playback.h>
#include <winrt/Windows.Media.Render.h>
#include <winrt/Windows.Storage.h>
#include <winrt/Windows.UI.Xaml.h>
#include <winrt/Windows.UI.Xaml.Controls.h>
#include <winrt/Windows.UI.Xaml.Media.h>
#include <winrt/Windows.UI.h>
#include <winrt/Windows.UI.Core.h>
#include <winrt/Windows.Media.MediaProperties.h>
#include <winrt/Windows.Media.Audio.h>
#include <winrt/Windows.System.h>
#include <cmath>
#include "uwp_xaudio_probe.h"
#include <chrono>
#include <cstdio>
#include <mutex>
#include <string>

using namespace winrt;
using namespace Windows::UI::Xaml;
using namespace Windows::UI::Xaml::Controls;
using namespace Windows::Media::Playback;
using namespace std::chrono_literals;

using namespace Windows::Media::Audio;
using namespace Windows::Media::Render;
namespace {
void chime(void*, unsigned char* data, int bytes) {
    static unsigned n = 0;
    float* f = reinterpret_cast<float*>(data);
    for (int i=0; i<bytes/8; ++i, ++n) {
        double t = (n % 88200) / 44100.;
        double a = std::sin(3.14159265 * 4 * t);
        f[i*2] = f[i*2+1] = t < .5 && n < 529200 ? float(.055 * a*a*std::sin(6.2831853 * (t < .25 ? 880 : 1320) * t)) : 0;
    }
}
std::mutex guard;
std::wstring path;

void record(std::string const& event) {
    std::lock_guard lock(guard);
    FILE* out = nullptr;
    if (_wfopen_s(&out, path.c_str(), L"ab") || !out) return;
    auto now = std::chrono::system_clock::now().time_since_epoch();
    fprintf(out, "%lld %s\n", (long long)std::chrono::duration_cast<std::chrono::milliseconds>(now).count(), event.c_str());
    fclose(out);
}

std::string status(MediaPlaybackSession const& session) {
    const char* state = "unknown";
    switch (session.PlaybackState()) {
        case MediaPlaybackState::None: state = "idle"; break;
        case MediaPlaybackState::Opening: state = "opening"; break;
        case MediaPlaybackState::Buffering: state = "buffering"; break;
        case MediaPlaybackState::Playing: state = "playing"; break;
        case MediaPlaybackState::Paused: state = "paused"; break;
    }
    return std::string(state) + "  " + std::to_string(session.Position().count()/10000) + " ms";
}

struct App : ApplicationT<App> {
    MediaPlayer player{nullptr};
    DispatcherTimer timer{nullptr};
    TextBlock line{nullptr};

    AudioGraph graph{nullptr};
    AudioDeviceOutputNode output{nullptr};
    AudioFileInputNode input{nullptr};
    AudioStateMonitor monitor{nullptr};
    std::string mode;
    int ticks = 0;
    bool xa = false;
    int delay = 5;
    com_ptr<ID3D12Device> device;

    Windows::Media::Control::GlobalSystemMediaTransportControlsSessionManager sessions{nullptr};
    AudioStateMonitor mediaLevel{nullptr}, effectsLevel{nullptr};

    fire_and_forget observe() {
        auto lifetime = get_strong();
        try {
            sessions = co_await Windows::Media::Control::GlobalSystemMediaTransportControlsSessionManager::RequestAsync();
            record(sessions ? "session manager ready" : "no manager");
        } catch (hresult_error const& e) {
            record("manager error " + std::to_string(e.code().value) + " " + to_string(e.message()));
        }
    }

    std::string levels() {
        std::string result;
        try {
            if (mediaLevel) result += " media " + std::to_string((int)mediaLevel.SoundLevel());
            if (effectsLevel) result += " effects " + std::to_string((int)effectsLevel.SoundLevel());
            if (sessions) {
                auto list = sessions.GetSessions();
                result += " sessions " + std::to_string(list.Size());
                for (auto const& item : list) {
                    auto info = item.GetPlaybackInfo();
                    if (!info) continue;
                    auto type = info.PlaybackType();
                    result += " status " + std::to_string((int)info.PlaybackStatus()) +
                        " type " + (type ? std::to_string((int)type.Value()) : "unknown");
                }
            }
        } catch (hresult_error const& e) {
            result += " read error " + std::to_string(e.code().value);
        }
        return result;
    }

    void prepare() {
        if (mode.find("gpu") != std::string::npos) {
            auto hr = D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(device.put()));
            record("device " + std::to_string(hr));
        }
        if (mode.find("sdl") != std::string::npos) {
            HMODULE lib = LoadPackagedLibrary(L"SDL2.dll", 0);
            if (!lib) { record("SDL load failed " + std::to_string(GetLastError())); return; }
            auto ready = reinterpret_cast<void(*)()>(GetProcAddress(lib, "SDL_SetMainReady"));
            auto init = reinterpret_cast<int(*)(unsigned)>(GetProcAddress(lib, "SDL_Init"));
            auto sub = reinterpret_cast<int(*)(unsigned)>(GetProcAddress(lib, "SDL_InitSubSystem"));
            auto driver = reinterpret_cast<const char*(*)()>(GetProcAddress(lib, "SDL_GetCurrentAudioDriver"));
            if (!ready || !init || !sub || !driver) { record("SDL exports missing"); return; }
            ready();
            record("SDL init " + std::to_string(init(0)));
            record("SDL audio " + std::to_string(sub(0x10)));
            if (auto name = driver()) record(std::string("driver ") + name);
        }
    }

    fire_and_forget begin() {
        auto lifetime = get_strong();
        try {
            bool music = mode.ends_with("music");
            auto category = music ? AudioRenderCategory::GameMedia : AudioRenderCategory::GameEffects;
            Windows::Foundation::Uri uri(L"ms-appx:///loop.wav");
            record("begin " + mode);
            if (mode == "silent") co_return;
            if (mode.starts_with("graph")) {
                auto file = co_await Windows::Storage::StorageFile::GetFileFromApplicationUriAsync(uri);
                auto result = co_await AudioGraph::CreateAsync(AudioGraphSettings(category));
                record("graph " + std::to_string((int)result.Status()));
                graph = result.Graph();
                if (!graph) co_return;
                auto sink = co_await graph.CreateDeviceOutputNodeAsync();
                record("output " + std::to_string((int)sink.Status()));
                output = sink.DeviceOutputNode();
                if (!output) co_return;
                auto src = co_await graph.CreateFileInputNodeAsync(file);
                record("input " + std::to_string((int)src.Status()));
                input = src.FileInputNode();
                if (!input) co_return;
                input.AddOutgoingConnection(output);
                graph.Start();
            } else if (mode.starts_with("player")) {
                player = MediaPlayer();
                if (!mode.starts_with("player-auto")) player.CommandManager().IsEnabled(false);
                player.AudioCategory(music ? MediaPlayerAudioCategory::GameMedia : MediaPlayerAudioCategory::GameEffects);
                player.MediaFailed([](auto&&, MediaPlayerFailedEventArgs const& e){ record("failed " + to_string(e.ErrorMessage())); });
                player.Source(Windows::Media::Core::MediaSource::CreateFromUri(uri));
                player.Play();
            } else if (mode.starts_with("xa")) {
                auto hr = I_XAOpen(chime, music, false);
                record("XAudio2 open " + std::to_string(hr));
                xa = hr >= 0;
            }
            record("started");
        } catch (hresult_error const& e) {
            record("error " + std::to_string(e.code().value) + " " + to_string(e.message()));
        }
    }
    App() {
        record("App constructed");
        EnteredBackground([](auto&&, auto&&){ record("background"); });
        LeavingBackground([](auto&&, auto&&){ record("foreground"); });
        Suspending([](auto&&, auto&&){ record("suspending"); });
        Resuming([](auto&&, auto&&){ record("resuming"); });
    }

    void OnLaunched(Windows::ApplicationModel::Activation::LaunchActivatedEventArgs const&) {
        auto window = Window::Current();
        if (timer) { window.Activate(); return; }
        path = Windows::Storage::ApplicationData::Current().LocalFolder().Path().c_str();
        path += L"\\probe.log";
        record("launch");
        StackPanel panel;
        panel.VerticalAlignment(VerticalAlignment::Center);
        panel.HorizontalAlignment(HorizontalAlignment::Center);
        panel.Spacing(16);
        auto label = [&](wchar_t const* msg, double size) {
            TextBlock t;
            t.Text(msg);
            t.FontSize(size);
            t.Foreground(Media::SolidColorBrush(Windows::UI::Colors::White()));
            panel.Children().Append(t);
            return t;
        };
        mode = "silent";
        auto file = std::wstring(Windows::Storage::ApplicationData::Current().LocalFolder().Path()) + L"\\mode.txt";
        FILE* stream = nullptr;
        if (!_wfopen_s(&stream, file.c_str(), L"rb") && stream) {
            char buf[64]{};
            if (fgets(buf, sizeof(buf), stream)) mode = std::string(buf).substr(0, strcspn(buf, "\r\n"));
            fclose(stream);
        }
        record("mode " + mode + " budget " + std::to_string(Windows::System::MemoryManager::AppMemoryUsageLimit()));
        label(L"Game Audio Test", 42);
        label(to_hstring(mode).c_str(), 28);
        line = label(L"Listening for background music", 24);
        if (mode.find("late") != std::string::npos) delay = 30;
        label(delay == 30 ? L"30 seconds before output" : L"5 seconds before output", 20);
        Grid screen;
        screen.Background(Media::SolidColorBrush(Windows::UI::Color{255,44,25,65}));
        screen.Children().Append(panel);
        window.Content(screen);
        window.Activate();
        try {
            monitor = AudioStateMonitor::CreateForRenderMonitoring(AudioRenderCategory::GameMedia);
        } catch (...) { record("monitor unavailable"); }
        observe();
        try {
            mediaLevel = AudioStateMonitor::CreateForRenderMonitoring(AudioRenderCategory::Media);
            effectsLevel = AudioStateMonitor::CreateForRenderMonitoring(AudioRenderCategory::GameEffects);
        } catch (...) { record("other levels unavailable"); }
        timer = DispatcherTimer();
        timer.Interval(1s);
        timer.Tick([this](auto&&, auto&&) {
            ++ticks;
            if (ticks == 2) prepare();
            if (ticks == delay) begin();
            std::string s = std::to_string(ticks) + " s";
            if (monitor) s += "  level " + std::to_string((int)monitor.SoundLevel());
            s += levels();
            if (player) s += "  " + status(player.PlaybackSession());
            if (input) s += "  position " + std::to_string(input.Position().count()/10000);
            if (xa) s += "  frames " + std::to_string(I_XAPlayed()) + " error " + std::to_string(I_XAError());
            record(s);
            line.Text(to_hstring(s));
            if (ticks >= delay + 15) {
                if (xa) I_XAClose();
                if (graph) graph.Stop();
                if (player) player.Pause();
                timer.Stop();
                record("done");
            }
        });
        timer.Start();
    }
};
}

int __stdcall wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    init_apartment(apartment_type::multi_threaded);
    path = Windows::Storage::ApplicationData::Current().LocalFolder().Path().c_str();
    path += L"\\probe.log";
    record("main");
    try {
        Application::Start([](auto&&){
            record("start");
            try {
                static auto app = make<App>();
            } catch (hresult_error const& e) {
                record("construct error " + std::to_string(e.code().value) + " " + to_string(e.message()));
                throw;
            }
        });
    } catch (hresult_error const& e) {
        record("startup error " + std::to_string(e.code().value) + " " + to_string(e.message()));
    }
    return 0;
}
