// The engine creates configs and probes its home with narrow fopen. A desktop
// save must use the same file even if those bytes also decode as UTF-8.
#include "../src/save_file.hpp"

int main()
{
	const std::string path = "save-path-" + std::to_string(GetCurrentProcessId()) + "-\xC3\xA9.dat";
	std::FILE* original = std::fopen(path.c_str(), "wbx");
	if (!original)
		return 1;
	std::fputc('a', original);
	std::fclose(original);

	const auto loaded = save_file::LoadWithBackup(path, nullptr);
	if (loaded.status != save_file::LoadStatus::kLoaded || loaded.data != save_file::Bytes{'a'})
		return 2;
	if (!save_file::WriteAtomic(path, "b", 1).ok)
		return 3;

	std::FILE* updated = std::fopen(path.c_str(), "rb");
	if (!updated)
		return 4;
	const int value = std::fgetc(updated);
	std::fclose(updated);
	save_file::detail::Remove(path);
	if (value != 'b' || GetFileAttributesA(path.c_str()) != INVALID_FILE_ATTRIBUTES)
		return 5;
	std::printf("Desktop save matches narrow fopen on code page %u\n", GetACP());
	return 0;
}
