#include <errno.h>
#include <libgen.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>

#include "internal.h"

static int
diskstrmap__debug_log(struct diskstrmap *map, const char *fmt, ...)
{
	FILE *log_file;
	struct timeval tv;
	double now;
	va_list ap;

	log_file = map->log_file;
	if (!log_file) {
		return 0;
	}

	now = 0.0;
	if (!gettimeofday(&tv, NULL)) {
		now = (double)tv.tv_sec + (double)tv.tv_usec / 1000000.0;
	}
	fprintf(log_file, "%-12.12s [%5i] %12.3f  ", getprogname(), getpid(), now);
	va_start(ap, fmt);
	vfprintf(log_file, fmt, ap);
	va_end(ap);
	return fflush(log_file);
}

long
diskstrmap__lookup_slot(struct diskstrmap_cache *cache, char *key)
{
	long count;
	long low;
	long high;
	long mid;
	const char *strtab;
	int cmp;

	count = (long)cache->header.entry_count;
	if (!count) {
		low = 0;
		assert(low >= 0 && low <= count);
		return low;
	}

	low = 0;
	strtab = (const char *)&cache->entries[count];
	high = count - 1;
	while (1) {
		mid = (low + high) >> 1;
		assert(mid >= 0 && mid < count);
		cmp = strcmp(key, strtab + cache->entries[mid].key_offset);
		if (!cmp) {
			return mid;
		}
		if (cmp >= 0) {
			low = mid + 1;
		} else {
			high = mid - 1;
		}
		if (low > high) {
			break;
		}
	}

	assert(low >= 0 && low <= count);
	return low;
}

struct diskstrmap_cache *
cache_data__map_and_validate(char *path, bool reset_cache, bool *created_new)
{
	int fd;
	struct stat st;
	struct diskstrmap_cache *cache;
	char *temp_path;
	char header[16] = "XR1L";

	*created_new = false;
	if (!reset_cache && (fd = open(path, O_RDONLY)) >= 0) {
		if (fstat(fd, &st)) {
			syserror("couldn't get size of cache file '%s'", path);
			close(fd);
			return NULL;
		}
		if (st.st_size > 0x0f) {
			cache = mmap(NULL, st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
			if (cache == MAP_FAILED) {
				syserror("couldn't map cache file '%s' into memory", path);
				close(fd);
				return NULL;
			}
			close(fd);
			if (cache && *(uint32_t *)cache->header.magic == 1278300760U &&
			    cache->header.strtab_size + 16LL * cache->header.entry_count + 16 == (uint64_t)st.st_size) {
				return cache;
			}
			if (*(uint32_t *)cache->header.magic != 1278300760U) {
				warning("cache file '%s' has wrong magic number; resetting it", path);
			} else {
				warning("cache file '%s' appears to be corrupted (%ld, %ld, %ld); resetting it",
				    path,
				    (long)cache->header.strtab_size,
				    (long)cache->header.entry_count,
				    (long)st.st_size);
			}
			munmap(cache, st.st_size);
		} else {
			close(fd);
		}
	}

	temp_path = msprintf("%s-XXXXXXXX", path);
	fd = mkstemp(temp_path);
	if (fd < 0) {
		if (*__error() != ENOENT) {
			syserror("couldn't create cache file '%s'", temp_path);
			free(temp_path);
			return NULL;
		}
		{
			char *temp_copy = strdup(temp_path);
			char *dir = dirname(temp_copy);
			mkpath_np(dir, 0777);
			free(temp_copy);
		}
		fd = mkstemp(temp_path);
		if (fd < 0) {
			syserror("couldn't create cache file '%s'", temp_path);
			free(temp_path);
			return NULL;
		}
	}
	if (write(fd, header, sizeof(header)) != (ssize_t)sizeof(header)) {
		syserror("write out empty cache file '%s'", temp_path);
		close(fd);
		free(temp_path);
		return NULL;
	}
	close(fd);
	if (rename(temp_path, path)) {
		syserror("couldn't replace cache file '%s' with newly written file '%s'", path, temp_path);
		free(temp_path);
		return NULL;
	}
	free(temp_path);

	fd = open(path, O_RDONLY);
	if (fd < 0) {
		syserror("couldn't open cache file '%s'", path);
		return NULL;
	}
	if (fstat(fd, &st)) {
		syserror("couldn't get size of cache file '%s'", path);
		close(fd);
		return NULL;
	}
	cache = mmap(NULL, st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
	if (cache == MAP_FAILED) {
		syserror("couldn't map new cache file '%s' into memory (%s)", path, strerror(errno));
		close(fd);
		return NULL;
	}
	close(fd);
	*created_new = true;
	return cache;
}

struct diskstrmap *
diskstrmap_open(char *path, bool reset_cache, bool debug_log)
{
	struct diskstrmap_cache *contents;
	struct diskstrmap *map;
	bool created_new;

	assert(path && *path);
	contents = cache_data__map_and_validate(path, reset_cache, &created_new);
	if (!contents) {
		return NULL;
	}
	assert(contents != NULL && contents != MAP_FAILED);

	map = malloc(sizeof(*map));
	map->path = strdup(path);
	map->log_path = msprintf("%s.log", path);
	map->contents = contents;
	map->log_file = NULL;
	if (debug_log) {
		if (created_new) {
			unlink(map->log_path);
		}
		map->log_file = fopen(map->log_path, "a");
	}
	return map;
}

char *
diskstrmap_lookup(struct diskstrmap *map, char *key)
{
	unsigned long slot;
	unsigned long count;
	const char *strtab;

	slot = (unsigned long)diskstrmap__lookup_slot(map->contents, key);
	count = map->contents->header.entry_count;
	if (slot < count) {
		strtab = (const char *)&map->contents->entries[count];
		if (!strcmp(strtab + map->contents->entries[slot].key_offset, key)) {
			return (char *)(strtab + map->contents->entries[slot].value_offset);
		}
	}
	return NULL;
}

void
diskstrmap_insert(struct diskstrmap *map, char *key, const char *value)
{
	size_t slot;
	size_t entry_count;
	const char *strtab;
	bool replace_existing;
	char *temp_path;
	int fd;
	FILE *out;
	struct diskstrmap_cache header_copy;
	uint64_t entry_buf[2];
	size_t insert_tail_start;
	size_t old_strtab_size;
	size_t new_strtab_size;
	size_t key_len;
	size_t value_len;
	bool created_new;
	struct diskstrmap_cache *new_contents;

	slot = (size_t)diskstrmap__lookup_slot(map->contents, key);
	diskstrmap__debug_log(map, "insert '%s' => '%s')  [slot: %ld]\n", key, value, slot);
	entry_count = map->contents->header.entry_count;
	strtab = (const char *)&map->contents->entries[entry_count];
	replace_existing = slot < entry_count &&
	    strcmp(strtab + map->contents->entries[slot].key_offset, key) == 0;

	temp_path = msprintf("%s-XXXXXXXX", map->path);
	fd = mkstemp(temp_path);
	if (fd < 0) {
		syserror("couldn't create cache file '%s'", temp_path);
		free(temp_path);
		return;
	}
	out = fdopen(fd, "wb");
	if (!out) {
		syserror("couldn't open newly created cache file '%s'", temp_path);
		close(fd);
		free(temp_path);
		return;
	}

	header_copy = *map->contents;
	if (replace_existing) {
		entry_buf[0] = map->contents->entries[slot].key_offset;
		insert_tail_start = slot + 1;
		old_strtab_size = header_copy.header.strtab_size;
	} else {
		entry_buf[0] = header_copy.header.strtab_size;
		++header_copy.header.entry_count;
		insert_tail_start = slot;
		old_strtab_size = header_copy.header.strtab_size + strlen(key) + 1;
	}
	entry_buf[1] = old_strtab_size;
	header_copy.header.strtab_size = old_strtab_size + strlen(value) + 1;

	fwrite(&header_copy, 0x10uLL, 1uLL, out);
	if (slot) {
		fwrite(map->contents->entries, 0x10uLL, slot, out);
	}
	fwrite(entry_buf, 0x10uLL, 1uLL, out);
	if (insert_tail_start != entry_count) {
		fwrite(&map->contents->entries[insert_tail_start], 0x10uLL, entry_count - insert_tail_start, out);
	}
	fwrite(strtab, map->contents->header.strtab_size, 1uLL, out);
	if (!replace_existing) {
		key_len = strlen(key);
		fwrite(key, key_len + 1, 1uLL, out);
	}
	value_len = strlen(value);
	fwrite(value, value_len + 1, 1uLL, out);

	if (ferror(out)) {
		syserror("there were errors while writing file '%s'", temp_path);
		fclose(out);
		free(temp_path);
		return;
	}
	fclose(out);
	if (rename(temp_path, map->path)) {
		syserror("couldn't rename cache file '%s' to '%s'", temp_path, map->path);
		free(temp_path);
		return;
	}

	new_contents = cache_data__map_and_validate(map->path, 0, &created_new);
	if (!new_contents) {
		warning("unable to reopen cache after update", map->path, value, slot);
		free(temp_path);
		return;
	}
	munmap(map->contents,
	    map->contents->header.strtab_size + 16LL * map->contents->header.entry_count + 16);
	map->contents = new_contents;

	if (map->log_file) {
		FILE *log_file;
		unsigned long i;
		const char *new_strtab;
		size_t total_size;
		const unsigned char *bytes;

		log_file = map->log_file;
		fprintf(log_file, "%scache: %p\n", "                                     ", new_contents);
		fprintf(log_file, "%s.magic: %4.4s\n", "                                     ", new_contents->header.magic);
				fprintf(log_file, "%s.numEntries: %u\n", "                                     ", new_contents->header.entry_count);
				fprintf(log_file, "%s.strTableSize: %li\n", "                                     ", new_contents->header.strtab_size);
		fprintf(log_file, "%s.entries: {\n", "                                     ");
		new_strtab = (const char *)&new_contents->entries[new_contents->header.entry_count];
		for (i = 0; i < new_contents->header.entry_count; ++i) {
			fprintf(log_file,
			    "%s    '%s'(ofs:%li) --> '%s'(ofs:%li)\n",
			    "                                     ",
			    new_strtab + new_contents->entries[i].key_offset,
			    new_contents->entries[i].key_offset,
			    new_strtab + new_contents->entries[i].value_offset,
			    new_contents->entries[i].value_offset);
		}
		fprintf(log_file, "%s }\n", "                                     ");
		total_size = new_contents->header.strtab_size + 16LL * new_contents->header.entry_count + 16;
		bytes = (const unsigned char *)new_contents;
		for (i = 0; i < total_size; i += 16) {
			size_t j;
			fprintf(log_file, "%s%08lx:", "                                     ", i);
			for (j = 0; j != 16; ++j) {
				if ((j & 1) == 0) {
					fputc(' ', log_file);
				}
				if (i + j >= total_size) {
					fwrite("  ", 2uLL, 1uLL, log_file);
				} else {
					fprintf(log_file, "%02x", bytes[i + j]);
				}
			}
			fwrite("  ", 2uLL, 1uLL, log_file);
			for (j = 0; j != 16; ++j) {
				int ch;
				if (i + j >= total_size) {
					ch = ' ';
				} else {
					ch = isprint(bytes[i + j]) ? bytes[i + j] : '.';
				}
				fputc(ch, log_file);
			}
			fputc('\n', log_file);
		}
		fflush(log_file);
	}

	free(temp_path);
}
