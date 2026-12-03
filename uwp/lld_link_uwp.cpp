// Wrapper around lld-link.exe for MSBuild UWP projects.
// MSBuild's AppContainer Link target emits /WINMD:NO and /WINMDFILE:... even
// when no WinRT metadata is generated; lld-link rejects those MSVC-only flags.
// This wrapper strips them from argv and @response files and forwards to the
// real lld-link.exe named in the sibling lld-link-uwp.txt file.

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <cstdio>
#include <cstring>
#include <cwchar>
#include <cwctype>
#include <iterator>
#include <string>
#include <vector>

namespace {

bool IsWinmdFlag(const std::wstring &arg)
{
	if (arg.size() < 6 || (arg[0] != L'/' && arg[0] != L'-'))
		return false;
	std::wstring upper;
	upper.reserve(arg.size());
	for (wchar_t ch : arg)
		upper.push_back(static_cast<wchar_t>(std::towupper(ch)));
	return upper == L"/WINMD" || upper == L"-WINMD"
		|| upper.rfind(L"/WINMD:", 0) == 0 || upper.rfind(L"-WINMD:", 0) == 0
		|| upper.rfind(L"/WINMDFILE:", 0) == 0 || upper.rfind(L"-WINMDFILE:", 0) == 0
		|| upper.rfind(L"/WINMDKEYFILE:", 0) == 0 || upper.rfind(L"-WINMDKEYFILE:", 0) == 0
		|| upper == L"/WINMDDELAYSIGN" || upper == L"-WINMDDELAYSIGN"
		|| upper.rfind(L"/WINMDDELAYSIGN:", 0) == 0 || upper.rfind(L"-WINMDDELAYSIGN:", 0) == 0;
}

bool ReadTextFile(const std::wstring &path, std::wstring &out)
{
	HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
		OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
	if (h == INVALID_HANDLE_VALUE)
		return false;
	LARGE_INTEGER size{};
	if (!GetFileSizeEx(h, &size) || size.QuadPart < 0 || size.QuadPart > (64LL << 20))
	{
		CloseHandle(h);
		return false;
	}
	std::string bytes(static_cast<size_t>(size.QuadPart), '\0');
	DWORD total = 0;
	while (total < bytes.size())
	{
		DWORD got = 0;
		if (!ReadFile(h, bytes.data() + total, static_cast<DWORD>(bytes.size() - total), &got, nullptr) || got == 0)
		{
			CloseHandle(h);
			return false;
		}
		total += got;
	}
	CloseHandle(h);

	if (bytes.size() >= 2 && static_cast<unsigned char>(bytes[0]) == 0xFF
		&& static_cast<unsigned char>(bytes[1]) == 0xFE)
	{
		size_t count = (bytes.size() - 2) / sizeof(wchar_t);
		out.resize(count);
		if (count)
			memcpy(out.data(), bytes.data() + 2, count * sizeof(wchar_t));
		return true;
	}
	const char *start = bytes.data();
	int len = static_cast<int>(bytes.size());
	if (len >= 3 && static_cast<unsigned char>(start[0]) == 0xEF
		&& static_cast<unsigned char>(start[1]) == 0xBB
		&& static_cast<unsigned char>(start[2]) == 0xBF)
	{
		start += 3;
		len -= 3;
	}
	if (len == 0)
	{
		out.clear();
		return true;
	}
	int wlen = MultiByteToWideChar(CP_UTF8, 0, start, len, nullptr, 0);
	if (wlen <= 0)
		return false;
	out.resize(static_cast<size_t>(wlen));
	MultiByteToWideChar(CP_UTF8, 0, start, len, out.data(), wlen);
	return true;
}

bool WriteUtf16LeFile(const std::wstring &path, const std::wstring &text)
{
	HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr,
		CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
	if (h == INVALID_HANDLE_VALUE)
		return false;
	const unsigned char bom[2] = {0xFF, 0xFE};
	DWORD written = 0;
	bool ok = WriteFile(h, bom, 2, &written, nullptr) && written == 2;
	if (ok && !text.empty())
	{
		const char *ptr = reinterpret_cast<const char *>(text.data());
		size_t remaining = text.size() * sizeof(wchar_t);
		while (remaining > 0)
		{
			DWORD chunk = remaining > (1u << 20) ? (1u << 20) : static_cast<DWORD>(remaining);
			if (!WriteFile(h, ptr, chunk, &written, nullptr) || written != chunk)
			{
				ok = false;
				break;
			}
			ptr += chunk;
			remaining -= chunk;
		}
	}
	CloseHandle(h);
	return ok;
}

std::wstring FilterResponseText(const std::wstring &text)
{
	std::wstring out;
	out.reserve(text.size());
	size_t i = 0;
	const size_t n = text.size();
	while (i < n)
	{
		while (i < n && std::iswspace(text[i]))
			++i;
		if (i >= n)
			break;
		size_t start = i;
		std::wstring unquoted;
		bool inQuotes = false;
		while (i < n)
		{
			wchar_t ch = text[i];
			if (ch == L'"')
			{
				inQuotes = !inQuotes;
				++i;
				continue;
			}
			if (!inQuotes && std::iswspace(ch))
				break;
			unquoted.push_back(ch);
			++i;
		}
		if (!IsWinmdFlag(unquoted))
		{
			if (!out.empty())
				out.push_back(L' ');
			out.append(text, start, i - start);
		}
	}
	return out;
}

std::wstring QuoteArg(const std::wstring &arg)
{
	if (!arg.empty() && arg.find_first_of(L" \t\n\v\"") == std::wstring::npos)
		return arg;
	std::wstring out = L"\"";
	size_t backslashes = 0;
	for (wchar_t ch : arg)
	{
		if (ch == L'\\')
		{
			++backslashes;
		}
		else if (ch == L'"')
		{
			out.append(backslashes * 2 + 1, L'\\');
			out.push_back(L'"');
			backslashes = 0;
		}
		else
		{
			out.append(backslashes, L'\\');
			out.push_back(ch);
			backslashes = 0;
		}
	}
	out.append(backslashes * 2, L'\\');
	out.push_back(L'"');
	return out;
}

std::wstring Trim(std::wstring s)
{
	while (!s.empty() && std::iswspace(s.front()))
		s.erase(s.begin());
	while (!s.empty() && std::iswspace(s.back()))
		s.pop_back();
	return s;
}

} // namespace

int wmain(int argc, wchar_t **argv)
{
	wchar_t selfPath[MAX_PATH * 4]{};
	DWORD selfLen = GetModuleFileNameW(nullptr, selfPath, static_cast<DWORD>(std::size(selfPath)));
	if (selfLen == 0 || selfLen >= std::size(selfPath))
	{
		std::fwprintf(stderr, L"lld-link-uwp: failed to locate wrapper executable\n");
		return 1;
	}
	std::wstring dir(selfPath, selfLen);
	size_t slash = dir.find_last_of(L"\\/");
	dir = slash == std::wstring::npos ? L"." : dir.substr(0, slash);

	std::wstring realLld;
	if (!ReadTextFile(dir + L"\\lld-link-uwp.txt", realLld))
	{
		std::fwprintf(stderr, L"lld-link-uwp: failed to read %ls\\lld-link-uwp.txt\n", dir.c_str());
		return 1;
	}
	realLld = Trim(realLld);
	if (realLld.empty())
	{
		std::fwprintf(stderr, L"lld-link-uwp: lld-link-uwp.txt is empty\n");
		return 1;
	}

	std::vector<std::wstring> tempFiles;
	std::wstring cmd = QuoteArg(realLld);
	for (int i = 1; i < argc; ++i)
	{
		std::wstring arg = argv[i];
		if (IsWinmdFlag(arg))
			continue;
		if (!arg.empty() && arg[0] == L'@')
		{
			std::wstring rspPath = arg.substr(1);
			std::wstring rspText;
			if (!ReadTextFile(rspPath, rspText))
			{
				std::fwprintf(stderr, L"lld-link-uwp: failed to read response file %ls\n", rspPath.c_str());
				return 1;
			}
			std::wstring filtered = FilterResponseText(rspText);
			wchar_t tempDir[MAX_PATH + 1]{};
			wchar_t tempFile[MAX_PATH + 1]{};
			if (!GetTempPathW(MAX_PATH + 1, tempDir) || !GetTempFileNameW(tempDir, L"lld", 0, tempFile))
			{
				std::fwprintf(stderr, L"lld-link-uwp: failed to create temporary response file\n");
				return 1;
			}
			if (!WriteUtf16LeFile(tempFile, filtered))
			{
				DeleteFileW(tempFile);
				std::fwprintf(stderr, L"lld-link-uwp: failed to write temporary response file\n");
				return 1;
			}
			tempFiles.push_back(tempFile);
			arg = std::wstring(L"@") + tempFile;
		}
		cmd.push_back(L' ');
		cmd.append(QuoteArg(arg));
	}

	STARTUPINFOW si{};
	si.cb = sizeof(si);
	PROCESS_INFORMATION pi{};
	std::vector<wchar_t> mutableCmd(cmd.begin(), cmd.end());
	mutableCmd.push_back(L'\0');
	BOOL ok = CreateProcessW(realLld.c_str(), mutableCmd.data(), nullptr, nullptr,
		TRUE, 0, nullptr, nullptr, &si, &pi);
	DWORD exitCode = 1;
	if (!ok)
	{
		std::fwprintf(stderr, L"lld-link-uwp: CreateProcessW failed for %ls (error %lu)\n",
			realLld.c_str(), GetLastError());
	}
	else
	{
		WaitForSingleObject(pi.hProcess, INFINITE);
		GetExitCodeProcess(pi.hProcess, &exitCode);
		CloseHandle(pi.hThread);
		CloseHandle(pi.hProcess);
	}
	for (const std::wstring &f : tempFiles)
		DeleteFileW(f.c_str());
	return static_cast<int>(exitCode);
}
