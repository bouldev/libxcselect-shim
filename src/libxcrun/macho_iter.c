#include <mach-o/fat.h>
#include <mach-o/loader.h>
#include <mach/machine.h>
#include <mach-o/swap.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <syslog.h>
#include <unistd.h>

#include "internal.h"

static char *
__read_macho_header_and_load_commands(int fd, off_t offset, off_t file_size)
{
	union {
		struct mach_header mh;
		struct mach_header_64 mh64;
		unsigned char bytes[sizeof(struct mach_header_64)];
	} header;
	ssize_t bytes_read;
	uint32_t magic;
	uint32_t sizeofcmds;
	size_t header_size;
	size_t commands_span;
	off_t end_offset;
	char *out;

	memset(&header, 0, sizeof(header));
	bytes_read = pread(fd, &header, sizeof(header), offset);
	if (bytes_read < 0) {
		syslog(LOG_ERR, "Failed to read mach header at offset %lld : %s", (long long)offset, strerror(*__error()));
		return NULL;
	}
	if (bytes_read != sizeof(struct mach_header) && bytes_read != sizeof(struct mach_header_64)) {
		syslog(LOG_ERR, "Expected to read at least sizeof(struct mach_header) but only got %zd bytes", bytes_read);
		return NULL;
	}

	magic = header.mh.magic;
	sizeofcmds = header.mh.sizeofcmds;
	if ((int32_t)magic > -17958195) {
		if (magic == MH_MAGIC) {
			header_size = sizeof(struct mach_header);
		} else if (magic == MH_MAGIC_64) {
			if (bytes_read != sizeof(struct mach_header_64)) {
				syslog(LOG_ERR, "Got 64-bit magic but didn't read size of 64-bit mach header");
				return NULL;
			}
			header_size = sizeof(struct mach_header_64);
		} else {
			syslog(LOG_ERR, "Unknown magic in macho header at offset %llu: 0x%08x", (unsigned long long)offset, magic);
			return NULL;
		}
	} else if (magic == MH_CIGAM) {
		sizeofcmds = OSSwapInt32(sizeofcmds);
		header_size = sizeof(struct mach_header);
	} else if (magic == MH_CIGAM_64) {
		sizeofcmds = OSSwapInt32(sizeofcmds);
		if (bytes_read != sizeof(struct mach_header_64)) {
			syslog(LOG_ERR, "Got 64-bit magic but didn't read size of 64-bit mach header");
			return NULL;
		}
		header_size = sizeof(struct mach_header_64);
	} else {
		syslog(LOG_ERR, "Unknown magic in macho header at offset %llu: 0x%08x", (unsigned long long)offset, magic);
		return NULL;
	}

	commands_span = (size_t)sizeofcmds;
	if ((uint64_t)header.mh.ncmds * 8ULL > (uint64_t)sizeofcmds) {
		syslog(LOG_ERR,
		    "Space required for total size of load commands (%llu) is greater than indicated size of commands (%u).",
		    (unsigned long long)header.mh.ncmds * 8ULL,
		    sizeofcmds);
		return NULL;
	}

	end_offset = offset + (off_t)(header_size + commands_span);
	if (end_offset < offset || end_offset >= file_size) {
		syslog(LOG_ERR, "File is not large enough to contain commands with length %u", sizeofcmds);
		return NULL;
	}

	out = malloc(header_size + commands_span);
	if (!out) {
		syslog(LOG_ERR, "Failed to allocate %llu bytes: %s",
		    (unsigned long long)(header_size + commands_span),
		    strerror(*__error()));
		return NULL;
	}

	memcpy(out, &header, header_size);
	bytes_read = pread(fd, out + header_size, commands_span, offset + (off_t)header_size);
	if (bytes_read < 0) {
		syslog(LOG_ERR, "Failed to read %u bytes at offset %lld : %s",
		    sizeofcmds,
		    (long long)(offset + (off_t)header_size),
		    strerror(*__error()));
		free(out);
		return NULL;
	}
	if ((size_t)bytes_read != commands_span) {
		syslog(LOG_ERR, "Expected to read %u bytes of commands but only got %zd bytes", sizeofcmds, bytes_read);
		free(out);
		return NULL;
	}

	return out;
}

int
parse_macho_iterate_slices_fd(int fd, const char *path, int (^iterator)(const struct fat_arch *fat_arch, const void *mh))
{
	struct stat st;
	int magic_buf[3];
	ssize_t bytes_read;
	uint32_t magic;
	struct fat_header fat_header;
	struct fat_arch *fat_archs;
	size_t arch_bytes;
	uint32_t i;
	int saw_failure;
	char *macho_header_and_load_commands;
	int result;

	memset(&st, 0, sizeof(st));
	magic_buf[0] = 0;
	if (fstat(fd, &st)) {
		syslog(LOG_ERR, "Failed to stat %s : %s", path, strerror(*__error()));
		return 0;
	}
	if (st.st_size <= 8) {
		syslog(LOG_ERR, "File at %s is not a valid mach-o (too small to contain a valid header)", path);
		return 0;
	}

	*__error() = 0;
	bytes_read = pread(fd, magic_buf, 4, 0);
	if (bytes_read != 4) {
		syslog(LOG_ERR, "Failed to read magic from %s : %s", path, strerror(*__error()));
		return 0;
	}

	if (magic_buf[0] <= -805638659) {
		if (magic_buf[0] != FAT_MAGIC && magic_buf[0] != FAT_CIGAM) {
			goto non_fat;
		}

		memset(&fat_header, 0, sizeof(fat_header));
		*__error() = 0;
		if (pread(fd, &fat_header, sizeof(fat_header), 0) != sizeof(fat_header)) {
			syslog(LOG_ERR, "Failed to read fat header of %s : %s", path, strerror(*__error()));
			return 0;
		}
		magic = fat_header.magic;
		if (fat_header.magic == FAT_CIGAM) {
			swap_fat_header(&fat_header, NX_LittleEndian);
			magic = fat_header.magic;
		}
		syslog(LOG_DEBUG, "Got fat header with magic 0x%08x and %u archs", magic, fat_header.nfat_arch);
		if (fat_header.nfat_arch >= 0x401) {
			syslog(LOG_ERR, "Number of fat archs %u exceeds the maximum %u", fat_header.nfat_arch, 0x400);
			return 0;
		}

		arch_bytes = (size_t)fat_header.nfat_arch * sizeof(struct fat_arch);
		if (st.st_size <= (off_t)(arch_bytes + sizeof(struct fat_header))) {
			syslog(LOG_ERR, "File is not large enough to contain %u fat arch headers and their referenced slices.",
			    fat_header.nfat_arch);
			return 0;
		}

		fat_archs = malloc(arch_bytes);
		if (!fat_archs) {
			return 0;
		}
		if (pread(fd, fat_archs, arch_bytes, sizeof(struct fat_header)) != (ssize_t)arch_bytes) {
			syslog(LOG_ERR, "Failed to read fat archs from %s : %s", path, strerror(*__error()));
			free(fat_archs);
			return 0;
		}
		swap_fat_arch(fat_archs, fat_header.nfat_arch, NX_LittleEndian);
		if (!fat_header.nfat_arch) {
			free(fat_archs);
			return 1;
		}

		saw_failure = 0;
		for (i = 0; i < fat_header.nfat_arch; ++i) {
			syslog(LOG_DEBUG,
			    "Evaluating fat slice with cputype %d; subtype %d; offset %u; size %u; align %u",
			    fat_archs[i].cputype,
			    fat_archs[i].cpusubtype,
			    fat_archs[i].offset,
			    fat_archs[i].size,
			    fat_archs[i].align);
			if (st.st_size <= (off_t)fat_archs[i].offset) {
				syslog(LOG_ERR, "Fat arch %u in %s specifies offset which is beyond the end of the file", i, path);
				free(fat_archs);
				return 0;
			}
			macho_header_and_load_commands =
			    __read_macho_header_and_load_commands(fd, fat_archs[i].offset, st.st_size);
			if (!macho_header_and_load_commands) {
				syslog(LOG_ERR, "Failed to read macho header and load commands in %s at %u", path, fat_archs[i].offset);
				free(fat_archs);
				return 0;
			}
			result = iterator(&fat_archs[i], macho_header_and_load_commands);
			free(macho_header_and_load_commands);
			saw_failure |= (result ^ 1);
			if (saw_failure & 1) {
				break;
			}
		}
		free(fat_archs);
		return 1;
	}

non_fat:
	if ((unsigned int)(magic_buf[0] + 17958194) >= 2) {
		if (magic_buf[0] != MH_CIGAM_64 && magic_buf[0] != MH_CIGAM) {
			syslog(LOG_ERR, "Unknown binary with magic 0x%08x at %s", (uint32_t)magic_buf[0], path);
			return 0;
		}
	}

	macho_header_and_load_commands = __read_macho_header_and_load_commands(fd, 0, st.st_size);
	if (!macho_header_and_load_commands) {
		syslog(LOG_ERR, "Failed to read macho header and load commands in %s at %u", path, 0);
		return 0;
	}
	iterator(NULL, macho_header_and_load_commands);
	free(macho_header_and_load_commands);
	return 1;
}
