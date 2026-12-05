#pragma once
// A PlayStation game's own name: a PBP has no game name in its file name (EBOOT.PBP, or a serial), only in the
// PARAM.SFO its header points at. banana-scrape matches the game by that TITLE when the file's stem says nothing
// itself (EBOOT, GAME, a serial), falling back to the stem when the PBP is malformed or has no usable TITLE. A stem
// that names the game (with its region tags, say) is kept: the TITLE has less of that.
//   PBP:  "\0PBP", the PARAM.SFO's offset at byte 8, ICON0's at 12 (the SFO ends before it), little-endian
//   SFO:  "\0PSF", key table's and data table's offsets at 8 and 12, the entry count at 16, entries from 20:
//         key offset (u16, into the key table), format (u16), data length (u32), data capacity (u32), data offset
//         (u32, into the data table). TITLE is format 0x0204: UTF-8, NUL-terminated.
// Header-only, so the scrape and its host test parse the same way.
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <string>

namespace banana
{
	namespace pbp
	{
		namespace detail
		{
			inline std::uint32_t le32(const unsigned char* p)
			{
				return (std::uint32_t)p[0] | (std::uint32_t)p[1] << 8 | (std::uint32_t)p[2] << 16 | (std::uint32_t)p[3] << 24;
			}
			inline std::uint16_t le16(const unsigned char* p) { return (std::uint16_t)((std::uint16_t)p[0] | (std::uint16_t)p[1] << 8); }
			// off + len inside [0, total), without wrapping
			inline bool inside(std::size_t off, std::size_t len, std::size_t total) { return off <= total && len <= total - off; }
			// UTF-8 as far as a game's title goes: no overlongs, no surrogates, nothing past U+10FFFF or cut short
			inline bool validUtf8(const unsigned char* s, std::size_t n)
			{
				for (std::size_t i = 0; i < n;)
				{
					unsigned char c = s[i];
					if (c < 0x80) { i++; continue; }
					std::size_t more;
					if (c >= 0xc2 && c <= 0xdf) more = 1;
					else if (c >= 0xe0 && c <= 0xef) more = 2;
					else if (c >= 0xf0 && c <= 0xf4) more = 3;
					else return false;
					if (i + more >= n) return false;	// (one past the last byte: the sequence is cut short)
					if ((s[i + 1] & 0xc0) != 0x80) return false;
					if (more == 2 && ((c == 0xe0 && s[i + 1] < 0xa0) || (c == 0xed && s[i + 1] > 0x9f))) return false;
					if (more == 3 && ((c == 0xf0 && s[i + 1] < 0x90) || (c == 0xf4 && s[i + 1] > 0x8f))) return false;
					for (std::size_t j = 2; j <= more; j++) if ((s[i + j] & 0xc0) != 0x80) return false;
					i += more + 1;
				}
				return true;
			}
			// PARAM.SFO's TITLE, "" when it isn't there or isn't a sound UTF-8 string
			inline std::string sfoTitle(const unsigned char* sfo, std::size_t size)
			{
				constexpr std::uint32_t kMaxEntries = 1024;
				constexpr std::uint32_t kMaxTitle = 4096;
				if (size < 20 || std::memcmp(sfo, "\0PSF", 4) != 0) return "";
				std::uint32_t keyStart = le32(sfo + 8), dataStart = le32(sfo + 12), count = le32(sfo + 16);
				if (count == 0 || count > kMaxEntries) return "";
				if (keyStart < 20 || dataStart < 20 || keyStart > size || dataStart > size || keyStart > dataStart) return "";
				std::size_t indexEnd = 20 + (std::size_t)count * 16;
				if (indexEnd > size || indexEnd > keyStart) return "";
				for (std::uint32_t i = 0; i < count; i++)
				{
					const unsigned char* e = sfo + 20 + (std::size_t)i * 16;
					std::uint16_t keyOff = le16(e), format = le16(e + 2);
					std::uint32_t dataLen = le32(e + 4), dataOff = le32(e + 12);
					if ((std::size_t)keyOff > dataStart - keyStart) continue;
					const unsigned char* key = sfo + keyStart + keyOff;
					std::size_t keyRoom = dataStart - (keyStart + keyOff);
					const void* nul = std::memchr(key, 0, keyRoom);
					if (!nul || (std::size_t)((const unsigned char*)nul - key) != 5 || std::memcmp(key, "TITLE", 5) != 0) continue;
					if (format != 0x0204 || dataLen == 0 || dataLen > kMaxTitle) return "";
					if (dataOff > size - dataStart || dataLen > size - dataStart - dataOff) return "";
					const unsigned char* data = sfo + dataStart + dataOff;
					std::size_t n = dataLen;
					if (const void* dNul = std::memchr(data, 0, n)) n = (std::size_t)((const unsigned char*)dNul - data);
					// (surrounding blanks are the writer's, not the game's name)
					std::size_t a = 0, b = n;
					while (a < b && (data[a] == ' ' || data[a] == '\t' || data[a] == '\r' || data[a] == '\n')) a++;
					while (b > a && (data[b - 1] == ' ' || data[b - 1] == '\t' || data[b - 1] == '\r' || data[b - 1] == '\n')) b--;
					if (b == a || b - a > kMaxTitle || !validUtf8(data + a, b - a)) return "";
					for (std::size_t j = a; j < b; j++) if (data[j] < 0x20 || data[j] == 0x7f) return "";
					return std::string((const char*)data + a, b - a);
				}
				return "";
			}
			constexpr std::size_t kPbpHeader = 40;
			constexpr std::size_t kMaxSfo = 1024 * 1024;	// (a real PARAM.SFO is a few KB: no card-sized read for a malformed one)
			// the SFO's bytes in [sfoOff, icon0Off) (or to the file's end when ICON0's offset is unusable)
			inline bool sfoSpan(std::uint64_t total, const unsigned char* header, std::uint64_t& sfoOff, std::uint64_t& sfoLen)
			{
				if (total < kPbpHeader || std::memcmp(header, "\0PBP", 4) != 0) return false;
				sfoOff = le32(header + 8);
				std::uint64_t iconOff = le32(header + 12);
				if (sfoOff < kPbpHeader) return false;
				std::uint64_t end = total;
				if (iconOff > sfoOff && iconOff <= total) end = iconOff;
				if (sfoOff > total) return false;
				sfoLen = end - sfoOff;
				return sfoLen >= 20 && sfoLen <= kMaxSfo;
			}
		}

		// a PBP's TITLE, "" when it has none (short, not a PBP, a malformed SFO, an empty or non-UTF-8 title)
		inline std::string titleFromBytes(const std::string& pbp)
		{
			const unsigned char* p = (const unsigned char*)pbp.data();
			std::uint64_t sfoOff, sfoLen;
			if (!detail::sfoSpan(pbp.size(), p, sfoOff, sfoLen)) return "";
			return detail::sfoTitle(p + sfoOff, (std::size_t)sfoLen);
		}

		// the same from a file, reading only its header and the SFO (not the rest of a game's many megabytes)
		inline std::string titleFromFile(const std::string& path)
		{
			std::ifstream f(path, std::ios::binary | std::ios::ate);
			if (!f) return "";
			std::streamoff total = f.tellg();
			if (total < (std::streamoff)detail::kPbpHeader) return "";
			f.seekg(0);
			unsigned char header[detail::kPbpHeader];
			f.read((char*)header, sizeof header);
			if (f.gcount() != (std::streamsize)sizeof header) return "";
			std::uint64_t sfoOff, sfoLen;
			if (!detail::sfoSpan((std::uint64_t)total, header, sfoOff, sfoLen)) return "";
			std::string sfo((std::size_t)sfoLen, '\0');
			f.seekg((std::streamoff)sfoOff);
			f.read(&sfo[0], (std::streamsize)sfo.size());
			if (f.gcount() != (std::streamsize)sfo.size()) return "";
			return detail::sfoTitle((const unsigned char*)sfo.data(), sfo.size());
		}

		// EBOOT, GAME, or a serial like SLUS-12345: a stem that names no game itself, so the TITLE is the better name
		inline bool genericStem(const std::string& stem)
		{
			if (stem.empty()) return true;
			std::string n;
			for (char c : stem) if (isalnum((unsigned char)c)) n += (char)tolower((unsigned char)c);
			if (n == "eboot" || n == "game" || n == "boot" || n == "start") return true;
			if (n.size() != 9) return false;
			for (std::size_t i = 0; i < 4; i++) if (!isalpha((unsigned char)n[i])) return false;
			for (std::size_t i = 4; i < 9; i++) if (!isdigit((unsigned char)n[i])) return false;
			return true;
		}
		// the name banana-scrape matches a game by: a generic .pbp stem's TITLE, else its file name without the extension
		inline std::string scrapeName(const std::string& path, const std::string& stem)
		{
			std::size_t dot = path.rfind('.'), slash = path.rfind('/');
			if (dot == std::string::npos || (slash != std::string::npos && dot < slash) || dot + 1 == path.size()) return stem;
			std::string ext = path.substr(dot + 1);
			for (char& c : ext) c = (char)tolower((unsigned char)c);
			if (ext != "pbp" || !genericStem(stem)) return stem;
			std::string title = titleFromFile(path);
			return title.empty() ? stem : title;
		}
	}
}
