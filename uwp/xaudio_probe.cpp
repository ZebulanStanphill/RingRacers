#include <Windows.h>
#include <xaudio2.h>
#include <atomic>
#include <thread>
#include "../src/uwp_xaudio_probe.h"

namespace
{
constexpr unsigned frames = 512;
constexpr unsigned count = 3;
float samples[count][frames * 2];
IXAudio2* engine;
IXAudio2MasteringVoice* output;
IXAudio2SourceVoice* source;
HANDLE wake;
std::thread* worker;
std::atomic<bool> stopping{false};
std::atomic<HRESULT> error{S_OK};

struct Events final : IXAudio2VoiceCallback
{
	void STDMETHODCALLTYPE OnVoiceProcessingPassStart(UINT32) override {}
	void STDMETHODCALLTYPE OnVoiceProcessingPassEnd() override {}
	void STDMETHODCALLTYPE OnStreamEnd() override {}
	void STDMETHODCALLTYPE OnBufferStart(void*) override {}
	void STDMETHODCALLTYPE OnLoopEnd(void*) override {}
	void STDMETHODCALLTYPE OnBufferEnd(void*) override { SetEvent(wake); }
	void STDMETHODCALLTYPE OnVoiceError(void*, HRESULT hr) override
	{
		error.store(hr);
		SetEvent(wake);
	}
} events;

// Buffers finish in submission order. Only reuse the oldest slot once
// GetState confirms that fewer than three are still owned by XAudio2.
void fill(void (*mix)(void*, unsigned char*, int))
{
	unsigned next = 0;
	while (!stopping.load() && SUCCEEDED(error.load()))
	{
		XAUDIO2_VOICE_STATE state{};
		source->GetState(&state, XAUDIO2_VOICE_NOSAMPLESPLAYED);
		if (state.BuffersQueued >= count)
		{
			WaitForSingleObjectEx(wake, 100, FALSE);
			continue;
		}
		auto bytes = reinterpret_cast<unsigned char*>(samples[next]);
		mix(nullptr, bytes, sizeof(samples[next]));
		XAUDIO2_BUFFER b{};
		b.pAudioData = bytes;
		b.AudioBytes = sizeof(samples[next]);
		HRESULT hr = source->SubmitSourceBuffer(&b);
		if (FAILED(hr))
		{
			error.store(hr);
			break;
		}
		next = (next + 1) % count;
	}
}
}

extern "C" void I_XAClose()
{
	stopping.store(true);
	if (worker)
	{
		SetEvent(wake);
		worker->join();
		delete worker;
		worker = nullptr;
	}
	if (source) source->DestroyVoice();
	if (output) output->DestroyVoice();
	if (engine) engine->Release();
	if (wake) CloseHandle(wake);
	source = nullptr;
	output = nullptr;
	engine = nullptr;
	wake = nullptr;
}

extern "C" int I_XAOpen(void (*mix)(void*, unsigned char*, int))
{
	stopping.store(false);
	error.store(S_OK);
	wake = CreateEventExW(nullptr, nullptr, 0, EVENT_MODIFY_STATE | SYNCHRONIZE);
	if (!wake) return HRESULT_FROM_WIN32(GetLastError());
	HRESULT hr = XAudio2Create(&engine, 0, XAUDIO2_DEFAULT_PROCESSOR);
	if (SUCCEEDED(hr))
		hr = engine->CreateMasteringVoice(&output, 2, 48000, 0, nullptr, nullptr, AudioCategory_GameEffects);
	WAVEFORMATEX fmt{WAVE_FORMAT_IEEE_FLOAT, 2, 44100, 44100 * 8, 8, 32, 0};
	if (SUCCEEDED(hr))
		hr = engine->CreateSourceVoice(&source, &fmt, 0, 1.0f, &events);
	if (SUCCEEDED(hr))
		hr = source->Start();
	if (SUCCEEDED(hr))
	{
		try { worker = new std::thread(fill, mix); }
		catch (...) { hr = E_OUTOFMEMORY; }
	}
	if (FAILED(hr)) I_XAClose();
	return hr;
}

extern "C" unsigned long long I_XAPlayed()
{
	XAUDIO2_VOICE_STATE state{};
	if (source) source->GetState(&state);
	return state.SamplesPlayed;
}

extern "C" int I_XAError() { return error.load(); }
