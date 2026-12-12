// DR. ROBOTNIK'S RING RACERS
//-----------------------------------------------------------------------------
// Copyright (C) 2026 by Zebulan Stanphill.
//
// This program is free software distributed under the
// terms of the GNU General Public License, version 2.
// See the 'LICENSE' file for more details.
//-----------------------------------------------------------------------------
/// \file  save_file.hpp
/// \brief [ZE]: Durable, atomic writes of save files, and loading them with a fallback to their backup
///
/// A power cut, a hard restart of the console, or a USB drive pulled out can stop a write at any point, and a file
/// system can keep a file's new size while the bytes written last never reached the disk (NTFS shows them as zeros).
/// So that one of these can't destroy a save:
///
/// - Every write goes to `<path>.tmp`, is flushed to the disk (`_commit` on Windows, `fsync` elsewhere) and closed,
///   all of it checked, and only then renamed over `<path>`. On a failure the `.tmp` is deleted and `<path>` is left
///   as it was.
/// - SaveWithBackup also keeps the previous save as `<path>.bak`: once the new save is safely in `<path>.tmp`, it
///   copies the current `<path>` to `<path>.bak.tmp` the same way (only if that file is whole: not empty, and passing
///   the validator when there is one, so a corrupt save never replaces a good backup), renames it over `<path>.bak`,
///   and then renames `<path>.tmp` over `<path>`. At every moment a complete save is on the disk under `<path>` or
///   `<path>.bak`.
/// - LoadWithBackup tries the backup only when the primary is missing or fails validation. An I/O error leaves
///   the contents unknown, so it stops the load and keeps both files. A save recovered from the
///   backup is written back to `<path>` (atomically, as above), so the next save copies a good file to the backup
///   rather than the broken one.
///
/// On Windows (UWP included) paths are UTF-8, or the ANSI code page when they aren't valid UTF-8, and only file APIs
/// that UWP apps may call are used: `_wfopen`, `_commit`, `MoveFileExW`, and `DeleteFileW`.
///
/// Header-only and free of engine types, so that the engine and the native tests (tests/save-file.cpp) share it.

#ifndef __SAVE_FILE_HPP__
#define __SAVE_FILE_HPP__

#include <cerrno>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <io.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

namespace save_file
{

using Bytes = std::vector<unsigned char>;

// Whether a file's bytes are a whole, usable save. On false, it says why in error.
using Validator = std::function<bool(const unsigned char* data, size_t size, std::string& error)>;

// Writes a file's contents to an open file; false (or an error on the stream) fails the write.
using Writer = std::function<bool(std::FILE* file)>;

namespace test
{
// Called before each step of a write that can fail ("open", "write", "commit", "close", "replace"); true makes that
// step fail. Only the tests set it.
inline bool (*fault)(const char* step) = nullptr;
} // namespace test

namespace detail
{

inline bool Fault(const char* step)
{
	return test::fault != nullptr && test::fault(step);
}

inline std::string ErrnoText(const char* what, const std::string& path, int error)
{
	std::string text = what;
	text += " ";
	text += path;
	if (error != 0)
	{
		text += ": ";
		text += std::strerror(error);
	}
	return text;
}

#ifdef _WIN32
inline std::wstring Widen(const std::string& path)
{
	// The engine's own paths are UTF-8 on UWP and usually ASCII on Windows; a path that isn't valid UTF-8 is taken to be
	// in the ANSI code page, as fopen would.
	const UINT pages[] = {CP_UTF8, CP_ACP};
	for (UINT page : pages)
	{
		const DWORD flags = page == CP_UTF8 ? MB_ERR_INVALID_CHARS : 0;
		const int n = MultiByteToWideChar(page, flags, path.c_str(), -1, nullptr, 0);
		if (n <= 0)
		{
			continue;
		}
		std::wstring wide(static_cast<size_t>(n), L'\0');
		if (MultiByteToWideChar(page, flags, path.c_str(), -1, &wide[0], n) == n)
		{
			wide.resize(static_cast<size_t>(n) - 1);
			return wide;
		}
	}
	return std::wstring();
}

inline std::string WindowsErrorText(const char* what, const std::string& path, DWORD error)
{
	return std::string(what) + " " + path + ": Windows error " + std::to_string(static_cast<unsigned long>(error));
}
#endif

inline std::FILE* Open(const std::string& path, const char* mode)
{
#ifdef _WIN32
	const std::wstring wide = Widen(path);
	if (wide.empty())
	{
		errno = EINVAL;
		return nullptr;
	}
	std::wstring widemode;
	for (const char* m = mode; *m; m++)
	{
		widemode += static_cast<wchar_t>(*m);
	}
	return _wfopen(wide.c_str(), widemode.c_str());
#else
	return std::fopen(path.c_str(), mode);
#endif
}

inline void Remove(const std::string& path)
{
#ifdef _WIN32
	const std::wstring wide = Widen(path);
	if (!wide.empty())
	{
		DeleteFileW(wide.c_str());
	}
#else
	::unlink(path.c_str()); // not remove(), which would delete an empty folder of that name
#endif
}

#ifndef _WIN32
// Makes a rename in the folder durable. Best effort: some file systems can't sync a folder.
inline void SyncFolderOf(const std::string& path)
{
	const size_t slash = path.find_last_of('/');
	const std::string folder = slash == std::string::npos ? std::string(".") : (slash == 0 ? std::string("/") : path.substr(0, slash));
	const int fd = ::open(folder.c_str(), O_RDONLY);
	if (fd >= 0)
	{
		::fsync(fd);
		::close(fd);
	}
}
#endif

// Renames from over to, replacing it, in one step
inline bool Replace(const std::string& from, const std::string& to, std::string& error)
{
	if (Fault("replace"))
	{
		error = "Couldn't replace " + to + " (test fault)";
		return false;
	}
#ifdef _WIN32
	const std::wstring widefrom = Widen(from);
	const std::wstring wideto = Widen(to);
	if (widefrom.empty() || wideto.empty())
	{
		error = "Couldn't convert the path " + to;
		return false;
	}
	if (!MoveFileExW(widefrom.c_str(), wideto.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
	{
		error = WindowsErrorText("Couldn't replace", to, GetLastError());
		return false;
	}
#else
	if (std::rename(from.c_str(), to.c_str()) != 0)
	{
		error = ErrnoText("Couldn't replace", to, errno);
		return false;
	}
	SyncFolderOf(to);
#endif
	return true;
}

// Sends what's buffered for file to the disk
inline bool Commit(std::FILE* file)
{
	if (std::fflush(file) != 0)
	{
		return false;
	}
#ifdef _WIN32
	return _commit(_fileno(file)) == 0;
#else
	return ::fsync(fileno(file)) == 0;
#endif
}

enum class ReadState
{
	kMissing,
	kFailed,
	kRead,
};

inline ReadState ReadAll(const std::string& path, Bytes& out, std::string& error)
{
	out.clear();
	std::FILE* file = Open(path, "rb");
	if (file == nullptr)
	{
		const int err = errno;
		if (err == ENOENT)
		{
			return ReadState::kMissing;
		}
		error = ErrnoText("Couldn't open", path, err);
		return ReadState::kFailed;
	}
	unsigned char chunk[65536];
	int readerror = 0;
	for (;;)
	{
		errno = 0;
		const size_t got = std::fread(chunk, 1, sizeof chunk, file);
		readerror = errno;
		out.insert(out.end(), chunk, chunk + got);
		if (got < sizeof chunk)
		{
			break;
		}
	}
	const bool failed = std::ferror(file) != 0;
	std::fclose(file);
	if (failed)
	{
		out.clear();
		error = ErrnoText("Couldn't read", path, readerror);
		return ReadState::kFailed;
	}
	return ReadState::kRead;
}

// Checks a file written through file, flushes it to the disk, and closes it; deletes it (path) on any failure
inline bool FinishDurable(std::FILE* file, const std::string& path, bool written, std::string& error)
{
	bool ok = true;
	if (Fault("write") || !written || std::ferror(file) != 0)
	{
		error = "Couldn't write " + path;
		ok = false;
	}
	if (ok && (Fault("commit") || !Commit(file)))
	{
		error = ErrnoText("Couldn't flush", path, errno);
		ok = false;
	}
	if (std::fclose(file) != 0 || Fault("close"))
	{
		if (ok)
		{
			error = ErrnoText("Couldn't close", path, errno);
		}
		ok = false;
	}
	if (!ok)
	{
		Remove(path);
	}
	return ok;
}

// Writes path in full and flushes it to the disk; deletes it on any failure
inline bool WriteDurable(const std::string& path, const Writer& write, const char* mode, std::string& error)
{
	std::FILE* file = Fault("open") ? nullptr : Open(path, mode);
	if (file == nullptr)
	{
		error = ErrnoText("Couldn't create", path, errno);
		Remove(path);
		return false;
	}
	const bool written = write(file);
	return FinishDurable(file, path, written, error);
}

inline Writer BytesWriter(const void* data, size_t size)
{
	return [data, size](std::FILE* file) { return size == 0 || std::fwrite(data, 1, size, file) == size; };
}

inline bool Validate(const Validator& validate, const Bytes& bytes, std::string& error)
{
	if (bytes.empty())
	{
		error = "The file is empty";
		return false;
	}
	return !validate || validate(bytes.data(), bytes.size(), error);
}

} // namespace detail

inline std::string TempPath(const std::string& path)
{
	return path + ".tmp";
}

inline std::string BackupPath(const std::string& path)
{
	return path + ".bak";
}

struct SaveResult
{
	bool ok = false;
	std::string error; // why the save failed
	std::string warning; // what went wrong with the backup of a save that succeeded
};

// Replaces path with what write writes, through path.tmp. mode is fopen's ("wb", or "w" for a text file).
inline SaveResult WriteAtomic(const std::string& path, const Writer& write, const char* mode = "wb")
{
	SaveResult result;
	const std::string temp = TempPath(path);
	if (!detail::WriteDurable(temp, write, mode, result.error))
	{
		return result;
	}
	if (!detail::Replace(temp, path, result.error))
	{
		detail::Remove(temp);
		return result;
	}
	result.ok = true;
	return result;
}

// Finishes a write that the caller began by opening temp (TempPath(path)) itself: checks the file, flushes it to the
// disk, closes it, and renames it over path. On a failure temp is deleted and path left as it was.
inline SaveResult CommitAtomic(std::FILE* file, const std::string& temp, const std::string& path)
{
	SaveResult result;
	if (!detail::FinishDurable(file, temp, true, result.error))
	{
		return result;
	}
	if (!detail::Replace(temp, path, result.error))
	{
		detail::Remove(temp);
		return result;
	}
	result.ok = true;
	return result;
}

inline SaveResult WriteAtomic(const std::string& path, const void* data, size_t size)
{
	return WriteAtomic(path, detail::BytesWriter(data, size), "wb");
}

// Replaces path with data, keeping the save it replaces as path.bak when that save is whole (not empty, and accepted by
// validate when one is given). The order of the steps keeps a complete save on the disk at every moment.
inline SaveResult SaveWithBackup(const std::string& path, const void* data, size_t size, const Validator& validate = nullptr)
{
	SaveResult result;
	const std::string temp = TempPath(path);
	const std::string backup = BackupPath(path);

	// 1. The new save, whole and on the disk, before anything else changes
	if (!detail::WriteDurable(temp, detail::BytesWriter(data, size), "wb", result.error))
	{
		return result;
	}

	// 2. The current save becomes the backup, by a copy, so that path never goes missing
	Bytes current;
	std::string readerror;
	switch (detail::ReadAll(path, current, readerror))
	{
		case detail::ReadState::kMissing:
			break;
		case detail::ReadState::kFailed:
			// An access failure does not tell us whether this save is safe to replace.
			detail::Remove(temp);
			result.error = readerror;
			return result;
		case detail::ReadState::kRead:
		{
			std::string invalid;
			if (!detail::Validate(validate, current, invalid))
			{
				result.warning = "The current save is damaged (" + invalid + "); kept the previous backup";
				break;
			}
			const std::string backuptemp = TempPath(backup);
			std::string backuperror;
			if (!detail::WriteDurable(backuptemp, detail::BytesWriter(current.data(), current.size()), "wb", backuperror)
				|| !detail::Replace(backuptemp, backup, backuperror))
			{
				detail::Remove(backuptemp);
				result.warning = backuperror + "; kept the previous backup";
			}
			break;
		}
	}

	// 3. The new save replaces the current one
	if (!detail::Replace(temp, path, result.error))
	{
		detail::Remove(temp);
		return result;
	}
	result.ok = true;
	return result;
}

enum class LoadStatus
{
	kLoaded, // path was whole
	kRecovered, // path was missing or damaged, and path.bak was whole
	kNotFound, // neither file exists
	kUnreadable, // primary I/O error, so we cannot safely replace it
	kFailed, // at least one exists, and neither is whole
};

struct LoadResult
{
	LoadStatus status = LoadStatus::kNotFound;
	Bytes data; // the accepted file's bytes, with kLoaded or kRecovered
	std::string error; // what was wrong with path, except when loaded or both missing
	std::string backuperror; // what was wrong with path.bak, with kFailed
	std::string restoreerror; // with kRecovered, why the backup couldn't be written back to path (empty if it was)
};

// Loads path, or path.bak if path is missing or damaged; validate decides what is whole (and may parse the bytes as it
// does). After validation, acceptBackup can exclude a whole backup belonging to a different game. Only a
// matching backup is written back. A whole primary always goes to the caller for its normal checks.
inline LoadResult LoadWithBackup(const std::string& path, const Validator& validate,
	const std::function<bool()>& acceptBackup = {})
{
	LoadResult result;
	bool anyexists = false;

	Bytes bytes;
	switch (detail::ReadAll(path, bytes, result.error))
	{
		case detail::ReadState::kMissing:
			result.error = "The file " + path + " is missing";
			break;
		case detail::ReadState::kFailed:
			// Falling back here would overwrite a potentially newer file on recovery or the next save.
			result.status = LoadStatus::kUnreadable;
			return result;
		case detail::ReadState::kRead:
			anyexists = true;
			if (detail::Validate(validate, bytes, result.error))
			{
				result.status = LoadStatus::kLoaded;
				result.data = std::move(bytes);
				result.error.clear();
				return result;
			}
			break;
	}

	const std::string backup = BackupPath(path);
	switch (detail::ReadAll(backup, bytes, result.backuperror))
	{
		case detail::ReadState::kMissing:
			result.backuperror = "The file " + backup + " is missing";
			break;
		case detail::ReadState::kFailed:
			anyexists = true;
			break;
		case detail::ReadState::kRead:
			if (detail::Validate(validate, bytes, result.backuperror))
			{
				if (acceptBackup && !acceptBackup())
				{
					result.backuperror = "The backup belongs to a different game data folder";
					break; // Like a missing backup. Only the primary counts.
				}
				result.status = LoadStatus::kRecovered;
				result.data = std::move(bytes);
				result.backuperror.clear();
				const SaveResult restored = WriteAtomic(path, result.data.data(), result.data.size());
				if (!restored.ok)
				{
					result.restoreerror = restored.error;
				}
				return result;
			}
			anyexists = true;
			break;
	}

	result.status = anyexists ? LoadStatus::kFailed : LoadStatus::kNotFound;
	if (!anyexists)
	{
		result.error.clear();
		result.backuperror.clear();
	}
	return result;
}

} // namespace save_file

#endif // __SAVE_FILE_HPP__
