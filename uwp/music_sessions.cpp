#include <windows.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Media.h>
#include <winrt/Windows.Media.Control.h>
#include <winrt/Windows.System.Threading.h>

#include <chrono>
#include <memory>

#include "../src/uwp_music_sessions.hpp"

namespace
{
using namespace winrt::Windows::Media::Control;
using winrt::Windows::System::Threading::ThreadPoolTimer;

// Only the worker touches WinRT sessions. GetSessions can stall for seconds
// when the player exits. Never queue overlapping reads or wait for one on quit.
struct SessionPoll
{
	srb2::audio::MusicSessionState state;
	std::atomic_flag busy = ATOMIC_FLAG_INIT;
	GlobalSystemMediaTransportControlsSessionManager manager {nullptr};

	bool music_playing()
	{
		if (!manager)
			manager = GlobalSystemMediaTransportControlsSessionManager::RequestAsync().get();
		if (!manager)
			return false;

		// Ring Racers registers no media session. The system's preferred
		// session may be paused even while another player is active.
		for (const auto& session : manager.GetSessions())
		{
			auto info = session.GetPlaybackInfo();
			if (!info || info.PlaybackStatus() != GlobalSystemMediaTransportControlsSessionPlaybackStatus::Playing)
				continue;
			auto type = info.PlaybackType();
			if (type && type.Value() == winrt::Windows::Media::MediaPlaybackType::Music)
				return true;
		}
		return false;
	}

	void sample() noexcept
	{
		if (busy.test_and_set(std::memory_order_acquire))
			return;
		const auto started = GetTickCount64();
		try
		{
			state.publish(music_playing(), started);
		}
		catch (...)
		{
			// On a disconnected session, reacquire the manager on the next
			// poll. The last good reading will expire even if this fails.
			manager = nullptr;
		}
		busy.clear(std::memory_order_release);
	}
};

// The engine starts and stops this only with the SDL playback device closed.
// Each timer owns its own state so a late poll cannot affect a new device.
std::shared_ptr<SessionPoll> current;
ThreadPoolTimer timer {nullptr};
}

void StartMusicSessions() noexcept
{
	try
	{
		auto poll = std::make_shared<SessionPoll>();
		timer = ThreadPoolTimer::CreatePeriodicTimer(
			[poll](const ThreadPoolTimer&) { poll->sample(); }, std::chrono::milliseconds(250));
		current = std::move(poll);
	}
	catch (...)
	{
		// Keep GameMedia monitoring even when media sessions are unavailable.
	}
}

void StopMusicSessions() noexcept
{
	current.reset();
	if (timer)
	{
		try { timer.Cancel(); } catch (...) {}
		timer = nullptr;
	}
}

int MusicSessionLevel(int system_level) noexcept
{
	return current ? current->state.level(system_level, GetTickCount64()) : system_level;
}
