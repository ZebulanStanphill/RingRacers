#include <Windows.h>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <roapi.h>
#include <windows.media.h>
#include <windows.media.audio.h>
#include <windows.media.render.h>
#include <wrl/client.h>
#include <wrl/event.h>
#include <wrl/implements.h>
#include <wrl/wrappers/corewrappers.h>

#include "../src/uwp_background_music.h"

void StartMusicSessions() noexcept;
void StopMusicSessions() noexcept;
int MusicSessionLevel(int system_level) noexcept;

namespace
{
namespace Media = ABI::Windows::Media;
using Media::Audio::IAudioStateMonitor;
using Microsoft::WRL::ComPtr;

// A late callback can still publish a level without touching the monitor or the audio graph.
// The upper bits hold a monotonic sequence number so the startup query cannot overwrite a newer callback.
static_assert(std::atomic<std::uint64_t>::is_always_lock_free);
std::atomic<std::uint64_t> g_state {UWP_BGM_FULL};

std::mutex g_mutex;
ComPtr<IAudioStateMonitor> g_monitor;
EventRegistrationToken g_token {};
bool g_hasToken = false;
bool g_ownRo = false;
DWORD g_roThreadId = 0;

constexpr int UnpackLevel(std::uint64_t state)
{
	return static_cast<int>(state & 3u);
}

constexpr std::uint64_t PackNextState(std::uint64_t previous, int level)
{
	return (((previous >> 2) + 1u) << 2) | static_cast<std::uint64_t>(level & 3);
}

void PublishLevel(int level)
{
	std::uint64_t previous = g_state.load(std::memory_order_acquire);
	while (!g_state.compare_exchange_weak(previous, PackNextState(previous, level),
		std::memory_order_acq_rel, std::memory_order_acquire))
	{
	}
}

int MapSoundLevel(Media::SoundLevel level)
{
	switch (level)
	{
	case Media::SoundLevel_Muted:
		return UWP_BGM_MUTED;
	case Media::SoundLevel_Low:
		return UWP_BGM_LOW;
	default:
		return UWP_BGM_FULL;
	}
}

// Return before cleanup so the factory and local callback release their references before RoUninitialize.
HRESULT Subscribe()
{
	HRESULT hr = RoInitialize(RO_INIT_MULTITHREADED);
	if (SUCCEEDED(hr))
	{
		g_ownRo = true;
		g_roThreadId = GetCurrentThreadId();
	}
	else if (hr != RPC_E_CHANGED_MODE)
		return hr;

	ComPtr<Media::Audio::IAudioStateMonitorStatics> statics;
	hr = RoGetActivationFactory(
		Microsoft::WRL::Wrappers::HStringReference(RuntimeClass_Windows_Media_Audio_AudioStateMonitor).Get(),
		IID_PPV_ARGS(&statics));
	if (FAILED(hr))
		return hr;

	hr = statics->CreateForRenderMonitoringWithCategory(Media::Render::AudioRenderCategory_GameMedia, &g_monitor);
	if (FAILED(hr))
		return hr;

	// Avoid marshaling back to the UI thread during shutdown.
	using Handler = ABI::Windows::Foundation::ITypedEventHandler<Media::Audio::AudioStateMonitor*, IInspectable*>;
	using AgileHandler = Microsoft::WRL::Implements<Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>,
		Handler, Microsoft::WRL::FtmBase>;
	auto callback = Microsoft::WRL::Callback<AgileHandler>([](IAudioStateMonitor* sender, IInspectable*) -> HRESULT {
		if (!sender)
			return S_OK;
		Media::SoundLevel level;
		if (FAILED(sender->get_SoundLevel(&level)))
			level = Media::SoundLevel_Full;
		PublishLevel(MapSoundLevel(level));
		return S_OK;
	});
	if (!callback)
		return E_OUTOFMEMORY;

	hr = g_monitor->add_SoundLevelChanged(callback.Get(), &g_token);
	g_hasToken = SUCCEEDED(hr);
	return hr;
}

void StopMonitor()
{
	if (g_hasToken)
		g_monitor->remove_SoundLevelChanged(g_token);
	g_hasToken = false;
	g_monitor.Reset();
	if (g_ownRo && GetCurrentThreadId() == g_roThreadId)
		RoUninitialize();
	g_ownRo = false;
	g_roThreadId = 0;
	PublishLevel(UWP_BGM_FULL);
}
} // namespace

extern "C" int I_UWPStartBackgroundMusicMonitor(int* initial_level)
{
	std::lock_guard<std::mutex> lock(g_mutex);
	// Capture the sequence before subscribing so any callback delivered during setup or query wins.
	StartMusicSessions();
	std::uint64_t expected = g_state.load(std::memory_order_acquire);
	HRESULT hr = g_monitor ? S_OK : Subscribe();
	if (SUCCEEDED(hr))
	{
		Media::SoundLevel level;
		hr = g_monitor->get_SoundLevel(&level);
		if (SUCCEEDED(hr))
		{
			g_state.compare_exchange_strong(expected, PackNextState(expected, MapSoundLevel(level)),
				std::memory_order_acq_rel, std::memory_order_acquire);
			if (initial_level)
				*initial_level = UnpackLevel(g_state.load(std::memory_order_acquire));
			return 0;
		}
	}

	StopMonitor();
	if (initial_level)
		*initial_level = UWP_BGM_FULL;
	return static_cast<int>(hr);
}

extern "C" void I_UWPStopBackgroundMusicMonitor(void)
{
	std::lock_guard<std::mutex> lock(g_mutex);
	StopMusicSessions();
	StopMonitor();
}

extern "C" int I_UWPGetBackgroundMusicLevel(void)
{
	return MusicSessionLevel(UnpackLevel(g_state.load(std::memory_order_acquire)));
}
