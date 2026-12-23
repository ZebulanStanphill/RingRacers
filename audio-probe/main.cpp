#include <windows.h>
#include <winrt/Windows.ApplicationModel.h>
#include <winrt/Windows.ApplicationModel.Activation.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Media.h>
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
#include <chrono>
#include <cstdio>
#include <mutex>
#include <string>

using namespace winrt;
using namespace Windows::UI::Xaml;
using namespace Windows::UI::Xaml::Controls;
using namespace Windows::Media::Playback;
using namespace std::chrono_literals;

namespace {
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

    int ticks = 0;
    bool testing = false;

    App() {
        record("App constructed");
        EnteredBackground([this](auto&&, auto&&){ record("background"); ticks = 0; });
        LeavingBackground([](auto&&, auto&&){ record("foreground"); });
        Suspending([](auto&&, auto&&){ record("suspending"); });
        Resuming([](auto&&, auto&&){ record("resuming"); });
    }

    void OnLaunched(Windows::ApplicationModel::Activation::LaunchActivatedEventArgs const&) {
        auto window = Window::Current();
        if (player) { window.Activate(); return; }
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
        label(L"Audio Probe", 42);
        line = label(L"Opening track…", 30);
        label(L"Open Ring Racers while the music plays.", 22);
        auto flag = std::wstring(Windows::Storage::ApplicationData::Current().LocalFolder().Path()) + L"\\pause.txt";
        testing = _wremove(flag.c_str()) == 0;
        label(testing ? L"Automatic playback test" : L"Use the Xbox Guide to pause or resume the loop.", 22);
        Grid screen;
        screen.Background(Media::SolidColorBrush(Windows::UI::Color{255,16,42,56}));
        screen.Children().Append(panel);
        window.Content(screen);
        window.Activate();
        try {
            player = MediaPlayer();
            player.AudioCategory(Windows::Media::Playback::MediaPlayerAudioCategory::Media);
            player.IsLoopingEnabled(true);
            player.MediaFailed([this,dispatcher = line.Dispatcher()](auto&&, MediaPlayerFailedEventArgs const& e) {
                auto msg = L"Playback failed  " + std::wstring(e.ErrorMessage());
                record(to_string(hstring(msg)));
                dispatcher.RunAsync(Windows::UI::Core::CoreDispatcherPriority::Normal,
                    [this,msg]{ line.Text(msg); timer.Stop(); });
            });
            player.PlaybackSession().PlaybackStateChanged([](auto const& session, auto&&) {
                record("state " + status(session));
            });
            timer = DispatcherTimer();
            timer.Interval(1s);
            timer.Tick([this](auto&&, auto&&) {
                if (testing) {
                    ++ticks;
                    if (ticks == 9 || ticks == 30 || ticks == 60) {
                        record("test pause");
                        player.Pause();
                    } else if (ticks == 11 || ticks == 32 || ticks == 63) {
                        record("test resume");
                        player.Play();
                    }
                }
                auto s = status(player.PlaybackSession());
                record("tick " + s);
                line.Text(to_hstring(s));
            });
            timer.Start();
            auto source = Windows::Media::Core::MediaSource::CreateFromUri(Windows::Foundation::Uri(L"ms-appx:///loop.wav"));
            MediaPlaybackItem item(source);
            auto props = item.GetDisplayProperties();
            props.Type(Windows::Media::MediaPlaybackType::Music);
            props.MusicProperties().Title(L"Audio Probe");
            item.ApplyDisplayProperties(props);
            player.Source(item);
            player.Play();
        } catch (hresult_error const& e) {
            if (timer) timer.Stop();
            record("error " + std::to_string(e.code().value) + " " + to_string(e.message()));
            line.Text(e.message());
        }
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
