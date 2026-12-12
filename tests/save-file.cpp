// Durable atomic saves with a backup, and loading with a fallback to it (src/save_file.hpp); runs without the engine.
#include "save_file.hpp"

#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

using namespace save_file;

#define CHECK(cond) \
	do \
	{ \
		if (!(cond)) \
		{ \
			std::fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #cond); \
			assert(false); \
			return 1; \
		} \
	} while (0)

#define RUN(test) \
	do \
	{ \
		if (test() != 0) \
		{ \
			std::fprintf(stderr, "%s failed\n", #test); \
			return 1; \
		} \
	} while (0)

static std::string g_dir;

// A save the validator accepts: "SAVE", a 4-byte little-endian length, the payload, and a byte that sums it
static Bytes MakeSave(const std::string& payload)
{
	Bytes out = {'S', 'A', 'V', 'E'};
	const uint32_t n = static_cast<uint32_t>(payload.size());
	for (int i = 0; i < 4; i++)
	{
		out.push_back(static_cast<unsigned char>(n >> (8 * i)));
	}
	unsigned char sum = 0;
	for (char c : payload)
	{
		out.push_back(static_cast<unsigned char>(c));
		sum = static_cast<unsigned char>(sum + static_cast<unsigned char>(c));
	}
	out.push_back(sum);
	return out;
}

static bool ValidSave(const unsigned char* data, size_t size, std::string& error)
{
	if (size < 9 || std::memcmp(data, "SAVE", 4) != 0)
	{
		error = "bad header";
		return false;
	}
	const uint32_t n = static_cast<uint32_t>(data[4]) | (static_cast<uint32_t>(data[5]) << 8)
		| (static_cast<uint32_t>(data[6]) << 16) | (static_cast<uint32_t>(data[7]) << 24);
	if (size != static_cast<size_t>(n) + 9)
	{
		error = "wrong length";
		return false;
	}
	unsigned char sum = 0;
	for (uint32_t i = 0; i < n; i++)
	{
		sum = static_cast<unsigned char>(sum + data[8 + i]);
	}
	if (sum != data[8 + n])
	{
		error = "bad checksum";
		return false;
	}
	return true;
}

static const Validator kValidator = ValidSave;

static bool Exists(const std::string& path)
{
	struct stat st;
	return ::stat(path.c_str(), &st) == 0;
}

static Bytes Read(const std::string& path)
{
	Bytes out;
	std::FILE* f = std::fopen(path.c_str(), "rb");
	if (f == nullptr)
	{
		return out;
	}
	int c;
	while ((c = std::fgetc(f)) != EOF)
	{
		out.push_back(static_cast<unsigned char>(c));
	}
	std::fclose(f);
	return out;
}

static void Write(const std::string& path, const Bytes& bytes)
{
	std::FILE* f = std::fopen(path.c_str(), "wb");
	assert(f != nullptr);
	if (!bytes.empty())
	{
		std::fwrite(bytes.data(), 1, bytes.size(), f);
	}
	std::fclose(f);
}

static void Clean(const std::string& path)
{
	for (const char* suffix : {"", ".tmp", ".bak", ".bak.tmp", ".bak.tmp.tmp"})
	{
		std::remove((path + suffix).c_str());
	}
}

static std::string Fresh(const char* name)
{
	const std::string path = g_dir + "/" + name;
	Clean(path);
	return path;
}

static bool NoTemps(const std::string& path)
{
	return !Exists(TempPath(path)) && !Exists(TempPath(BackupPath(path)));
}

static SaveResult Save(const std::string& path, const Bytes& bytes)
{
	return SaveWithBackup(path, bytes.data(), bytes.size(), kValidator);
}

// Fault injection: fail the step numbered g_failAt (counting from 1), counting every step in g_steps
static int g_failAt = 0;
static int g_steps = 0;
static std::vector<std::string> g_stepNames;
static bool CountingFault(const char* step)
{
	g_steps++;
	g_stepNames.push_back(step);
	return g_steps == g_failAt;
}

static void ArmFault(int at)
{
	g_failAt = at;
	g_steps = 0;
	g_stepNames.clear();
	test::fault = CountingFault;
}

static void DisarmFault()
{
	test::fault = nullptr;
}

static int TestFreshAndOverwrite()
{
	const std::string path = Fresh("fresh.sav");
	const Bytes a = MakeSave("first"), b = MakeSave("second"), c = MakeSave("third");

	SaveResult r = Save(path, a);
	CHECK(r.ok && r.error.empty() && r.warning.empty());
	CHECK(Read(path) == a);
	CHECK(!Exists(BackupPath(path)));
	CHECK(NoTemps(path));

	r = Save(path, b);
	CHECK(r.ok && r.warning.empty());
	CHECK(Read(path) == b);
	CHECK(Read(BackupPath(path)) == a);
	CHECK(NoTemps(path));

	r = Save(path, c);
	CHECK(r.ok && r.warning.empty());
	CHECK(Read(path) == c);
	CHECK(Read(BackupPath(path)) == b);
	CHECK(NoTemps(path));

	// Without a validator, any non-empty file is kept as the backup
	const Bytes d = MakeSave("fourth");
	r = SaveWithBackup(path, d.data(), d.size());
	CHECK(r.ok && Read(path) == d && Read(BackupPath(path)) == c && NoTemps(path));
	return 0;
}

// A failure at any step leaves a loadable save on the disk, and never anything but the old or the new one
static int TestEveryFailure()
{
	const Bytes a = MakeSave("aaaa"), b = MakeSave("bbbbbb"), c = MakeSave("cc");

	// How many steps a whole save takes, with a current save to back up
	const std::string path = Fresh("fault.sav");
	CHECK(Save(path, a).ok && Save(path, b).ok);
	ArmFault(0);
	CHECK(Save(path, c).ok);
	DisarmFault();
	const int steps = g_steps;
	CHECK(steps == 10); // open, write, commit, close and replace for the new save, and the same for the backup copy

	for (int at = 1; at <= steps; at++)
	{
		Clean(path);
		CHECK(Save(path, a).ok && Save(path, b).ok);
		ArmFault(at);
		const SaveResult r = Save(path, c);
		DisarmFault();
		const std::string failed = g_stepNames[static_cast<size_t>(at) - 1];

		const Bytes live = Read(path), backup = Read(BackupPath(path));
		CHECK(NoTemps(path));
		if (at <= 4)
		{
			// The new save couldn't be written: nothing changed
			CHECK(!r.ok && !r.error.empty());
			CHECK(live == b && backup == a);
		}
		else if (at <= 9)
		{
			// The backup copy failed: the save still happened, and the old backup is kept
			CHECK(r.ok && !r.warning.empty());
			CHECK(live == c && backup == a);
		}
		else
		{
			// The last rename failed: the backup is the current save, and the current save is unchanged
			CHECK(failed == "replace");
			CHECK(!r.ok && !r.error.empty());
			CHECK(live == b && backup == b);
		}
		const LoadResult loaded = LoadWithBackup(path, kValidator);
		CHECK(loaded.status == LoadStatus::kLoaded && loaded.data == live);
	}
	return 0;
}

// Before every step of a save, the files on the disk include a whole save: what a power cut at that moment would leave
static std::string g_watchPath;
static bool g_alwaysWhole = true;
static int g_snapshots = 0;
static bool SnapshotFault(const char*)
{
	g_snapshots++;
	std::string error;
	const Bytes live = Read(g_watchPath), backup = Read(BackupPath(g_watchPath));
	const bool liveok = !live.empty() && ValidSave(live.data(), live.size(), error);
	const bool backupok = !backup.empty() && ValidSave(backup.data(), backup.size(), error);
	if (!liveok && !backupok)
	{
		g_alwaysWhole = false;
	}
	// The live file is never missing once it has existed
	if (live.empty())
	{
		g_alwaysWhole = false;
	}
	return false;
}

static int TestNeverWithoutSave()
{
	const std::string path = Fresh("instant.sav");
	CHECK(Save(path, MakeSave("one")).ok);
	g_watchPath = path;
	g_alwaysWhole = true;
	g_snapshots = 0;
	test::fault = SnapshotFault;
	for (int i = 0; i < 4; i++)
	{
		CHECK(Save(path, MakeSave(std::string(static_cast<size_t>(i * 1000 + 1), static_cast<char>('a' + i)))).ok);
	}
	DisarmFault();
	CHECK(g_alwaysWhole);
	CHECK(g_snapshots == 40);
	return 0;
}

static int TestFailedOpen()
{
	// A folder where the .tmp would go makes the write fail for real, not through the test hook
	const std::string path = Fresh("blocked.sav");
	const Bytes a = MakeSave("a"), b = MakeSave("bb"), c = MakeSave("ccc");
	CHECK(Save(path, a).ok && Save(path, b).ok);
	CHECK(::mkdir(TempPath(path).c_str(), 0700) == 0);
	const SaveResult r = Save(path, c);
	CHECK(!r.ok && !r.error.empty());
	CHECK(Read(path) == b && Read(BackupPath(path)) == a);
	CHECK(::rmdir(TempPath(path).c_str()) == 0);

	// The same for the backup's .tmp: the save happens, the old backup stays
	CHECK(::mkdir(TempPath(BackupPath(path)).c_str(), 0700) == 0);
	const SaveResult r2 = Save(path, c);
	CHECK(r2.ok && !r2.warning.empty());
	CHECK(Read(path) == c && Read(BackupPath(path)) == a);
	CHECK(::rmdir(TempPath(BackupPath(path)).c_str()) == 0);
	CHECK(NoTemps(path));
	return 0;
}

static int TestRecovery()
{
	const Bytes a = MakeSave("older"), b = MakeSave("newer save");
	struct Damage
	{
		const char* name;
		Bytes bytes;
	};
	Bytes truncated = b;
	truncated.resize(truncated.size() / 2);
	Bytes flipped = b;
	flipped[10] ^= 0x40;
	const Damage damages[] = {
		{"bad header", Bytes{'N', 'O', 'P', 'E', 0, 0, 0, 0, 0}},
		{"zero-filled", Bytes(b.size(), 0)}, // NTFS after a power cut: the size was written, the data wasn't
		{"truncated", truncated},
		{"bad checksum", flipped},
		{"empty", Bytes()},
		{"missing", Bytes()},
	};
	for (const Damage& damage : damages)
	{
		const std::string path = Fresh("recover.sav");
		CHECK(Save(path, a).ok && Save(path, b).ok);
		CHECK(Read(BackupPath(path)) == a);
		if (std::strcmp(damage.name, "missing") == 0)
		{
			std::remove(path.c_str());
		}
		else
		{
			Write(path, damage.bytes);
		}

		const LoadResult loaded = LoadWithBackup(path, kValidator);
		CHECK(loaded.status == LoadStatus::kRecovered);
		CHECK(loaded.data == a);
		CHECK(!loaded.error.empty() && loaded.backuperror.empty() && loaded.restoreerror.empty());
		// The backup was written back, so the next save backs up a whole file
		CHECK(Read(path) == a && Read(BackupPath(path)) == a);
		CHECK(NoTemps(path));

		const Bytes c = MakeSave("after recovery");
		const SaveResult r = Save(path, c);
		CHECK(r.ok && r.warning.empty());
		CHECK(Read(path) == c && Read(BackupPath(path)) == a);
		CHECK(LoadWithBackup(path, kValidator).status == LoadStatus::kLoaded);
	}
	return 0;
}

// Without the write-back, a save after a recovery must still not copy a damaged file over the good backup
static int TestDamagedNeverBackedUp()
{
	const std::string path = Fresh("damaged.sav");
	const Bytes good = MakeSave("good"), x = MakeSave("x"), b = MakeSave("new"), c = MakeSave("newer");
	CHECK(Save(path, good).ok && Save(path, x).ok);
	CHECK(Read(BackupPath(path)) == good);
	Write(path, Bytes(12, 0));
	const SaveResult r = Save(path, b);
	CHECK(r.ok && !r.warning.empty());
	CHECK(Read(path) == b && Read(BackupPath(path)) == good);
	// And an empty one, even without a validator
	Write(path, Bytes());
	const SaveResult r2 = SaveWithBackup(path, c.data(), c.size());
	CHECK(r2.ok && !r2.warning.empty());
	CHECK(Read(path) == c && Read(BackupPath(path)) == good);
	return 0;
}

static int TestRestoreFails()
{
	const std::string path = Fresh("restore.sav");
	const Bytes a = MakeSave("a"), b = MakeSave("b");
	CHECK(Save(path, a).ok && Save(path, b).ok);
	const Bytes zeros(b.size(), 0);
	Write(path, zeros);
	for (int at = 1; at <= 5; at++)
	{
		ArmFault(at);
		const LoadResult loaded = LoadWithBackup(path, kValidator);
		DisarmFault();
		CHECK(loaded.status == LoadStatus::kRecovered && loaded.data == a);
		CHECK(!loaded.restoreerror.empty());
		CHECK(Read(path) == zeros && Read(BackupPath(path)) == a);
		CHECK(NoTemps(path));
	}
	return 0;
}

static int TestUnreadablePrimary()
{
	// ELOOP, even when running as root. A rename could still overwrite this entry.
	const std::string path = Fresh("unreadable.sav");
	const Bytes older = MakeSave("older");
	Write(BackupPath(path), older);
	CHECK(::symlink(path.c_str(), path.c_str()) == 0);
	const LoadResult loaded = LoadWithBackup(path, kValidator);
	CHECK(loaded.status == LoadStatus::kUnreadable && loaded.data.empty());
	CHECK(!loaded.error.empty() && loaded.backuperror.empty() && loaded.restoreerror.empty());
	struct stat st {};
	CHECK(::lstat(path.c_str(), &st) == 0 && S_ISLNK(st.st_mode));
	CHECK(!Save(path, MakeSave("new")).ok);
	CHECK(::lstat(path.c_str(), &st) == 0 && S_ISLNK(st.st_mode));
	CHECK(Read(BackupPath(path)) == older && NoTemps(path));
	CHECK(::unlink(path.c_str()) == 0);

	// On POSIX a directory can open for reading but fread fails.
	CHECK(::mkdir(path.c_str(), 0700) == 0);
	const LoadResult failed = LoadWithBackup(path, kValidator);
	CHECK(failed.status == LoadStatus::kUnreadable && !failed.error.empty() && failed.data.empty());
	CHECK(::rmdir(path.c_str()) == 0);
	CHECK(Read(BackupPath(path)) == older && NoTemps(path));
	Clean(path);
	return 0;
}

static int TestForeignBackup()
{
	const std::string path = Fresh("foreign.sav");
	const Bytes foreign = MakeSave("other folder"), ours = MakeSave("current folder"), bad(12, 0);
	bool matches = false;
	const auto load = [&]() {
		return LoadWithBackup(path, [&](const unsigned char* data, size_t size, std::string& error) {
			matches = Bytes(data, data + size) == ours;
			return ValidSave(data, size, error);
		}, [&]() { return matches; });
	};
	Write(BackupPath(path), foreign);
	const LoadResult rejected = load();
	CHECK(rejected.status == LoadStatus::kFailed && rejected.data.empty());
	CHECK(rejected.backuperror.find("different mod") != std::string::npos);
	CHECK(!Exists(path) && Read(BackupPath(path)) == foreign && NoTemps(path));
	Write(path, bad);
	CHECK(load().status == LoadStatus::kFailed && Read(path) == bad);
	CHECK(Read(BackupPath(path)) == foreign && NoTemps(path));
	Write(BackupPath(path), ours);
	CHECK(load().status == LoadStatus::kRecovered && Read(path) == ours);
	// A whole foreign primary must reach the engine's original error without falling back.
	Write(path, foreign);
	CHECK(load().status == LoadStatus::kLoaded && Read(path) == foreign);
	CHECK(Read(BackupPath(path)) == ours && NoTemps(path));
	Clean(path);
	return 0;
}

static int TestFailuresAndMissing()
{
	const std::string path = Fresh("broken.sav");
	LoadResult loaded = LoadWithBackup(path, kValidator);
	CHECK(loaded.status == LoadStatus::kNotFound && loaded.data.empty());
	CHECK(loaded.error.empty() && loaded.backuperror.empty());
	CHECK(!Exists(path) && !Exists(BackupPath(path)));

	// Both damaged
	Write(path, Bytes(20, 0));
	Write(BackupPath(path), Bytes{'S', 'A', 'V', 'E', 9, 0, 0, 0});
	loaded = LoadWithBackup(path, kValidator);
	CHECK(loaded.status == LoadStatus::kFailed && loaded.data.empty());
	CHECK(loaded.error == "bad header" && loaded.backuperror == "bad header");
	CHECK(Read(path) == Bytes(20, 0)); // left for the player to look at

	// Only a damaged save, no backup
	std::remove(BackupPath(path).c_str());
	loaded = LoadWithBackup(path, kValidator);
	CHECK(loaded.status == LoadStatus::kFailed && loaded.error == "bad header");
	CHECK(!loaded.backuperror.empty());

	// No save, only a damaged backup
	std::remove(path.c_str());
	Bytes trunc = MakeSave("payload");
	trunc.pop_back();
	Write(BackupPath(path), trunc);
	loaded = LoadWithBackup(path, kValidator);
	CHECK(loaded.status == LoadStatus::kFailed && loaded.backuperror == "wrong length");
	CHECK(!Exists(path));

	// A whole save beside a stale .tmp from an interrupted write
	Clean(path);
	const Bytes good = MakeSave("good");
	Write(path, good);
	Write(TempPath(path), Bytes(5, 0));
	loaded = LoadWithBackup(path, kValidator);
	CHECK(loaded.status == LoadStatus::kLoaded && loaded.data == good);
	CHECK(Save(path, MakeSave("next")).ok && NoTemps(path) && Read(BackupPath(path)) == good);
	return 0;
}

// The config's atomic replace (no backup)
static int TestWriteAtomic()
{
	const std::string path = Fresh("config.cfg");
	const std::string text = "// config\nsetting \"1\"\n";
	const Writer writeText = [&text](std::FILE* f) { return std::fputs(text.c_str(), f) >= 0; };
	CHECK(WriteAtomic(path, writeText, "w").ok);
	CHECK(Read(path) == Bytes(text.begin(), text.end()));
	CHECK(!Exists(TempPath(path)) && !Exists(BackupPath(path)));

	const std::string other = "// other\n";
	const Writer writeOther = [&other](std::FILE* f) { return std::fputs(other.c_str(), f) >= 0; };
	for (int at = 1; at <= 5; at++)
	{
		ArmFault(at);
		const SaveResult r = WriteAtomic(path, writeOther, "w");
		DisarmFault();
		CHECK(!r.ok && !r.error.empty());
		CHECK(Read(path) == Bytes(text.begin(), text.end()));
		CHECK(!Exists(TempPath(path)));
	}

	// A writer that reports a failure
	const SaveResult r = WriteAtomic(path, [](std::FILE* f) { std::fputs("partial", f); return false; }, "w");
	CHECK(!r.ok && Read(path) == Bytes(text.begin(), text.end()) && !Exists(TempPath(path)));

	// A missing folder fails cleanly
	const SaveResult missing = WriteAtomic(g_dir + "/no/such/folder.cfg", writeOther, "w");
	CHECK(!missing.ok && !missing.error.empty());

	CHECK(WriteAtomic(path, writeOther, "w").ok && Read(path) == Bytes(other.begin(), other.end()));

	// Bytes, including an empty file
	CHECK(WriteAtomic(path, nullptr, 0).ok && Read(path).empty() && Exists(path));
	return 0;
}

int main()
{
	const char* tmp = std::getenv("TMPDIR");
	std::string pattern = std::string(tmp != nullptr && *tmp ? tmp : "/tmp") + "/save-file-test-XXXXXX";
	const char* dir = ::mkdtemp(&pattern[0]);
	CHECK(dir != nullptr);
	g_dir = dir;

	RUN(TestFreshAndOverwrite);
	RUN(TestEveryFailure);
	RUN(TestNeverWithoutSave);
	RUN(TestFailedOpen);
	RUN(TestRecovery);
	RUN(TestDamagedNeverBackedUp);
	RUN(TestRestoreFails);
	RUN(TestUnreadablePrimary);
	RUN(TestForeignBackup);
	RUN(TestFailuresAndMissing);
	RUN(TestWriteAtomic);

	for (const char* name : {"fresh.sav", "fault.sav", "instant.sav", "blocked.sav", "recover.sav", "damaged.sav",
			 "restore.sav", "broken.sav", "config.cfg"})
	{
		Clean(g_dir + "/" + name);
	}
	::rmdir(g_dir.c_str());
	std::printf("save_file: all checks passed\n");
	return 0;
}
