/* aw-nx (2026-11-29): decompresses the LZX stream of an Advanced Warfare (Xbox 360) fastfile, for
 * tools/aw_fastfile_shaders.py. The stream is XMemCompress's: blocks of [u16 compressed size] data, or
 * [0xFF][u16 uncompressed size][u16 compressed size] data for a block that is not 32768 bytes long, ended by a zero
 * size; the blocks' data is one LZX bit stream (a 512 KiB window, no reset: the other window sizes fail at the first
 * block), decoded by libmspack's lzxd built with LZXD_XMEM_STREAM (no byte after an odd-sized uncompressed block).
 *
 *   cc -O2 -DLZXD_XMEM_STREAM -Isdk/thirdparty/libmspack/cabextract/mspack tools/aw_xmem_lzx.c \
 *      sdk/thirdparty/libmspack/cabextract/mspack/lzxd.c -o out/tools/aw_xmem_lzx
 *   aw_xmem_lzx <stream file> <output file>      exit code 0, and "blocks N in N out N" on stdout
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <mspack.h>

#include <lzx.h>

typedef struct {
  uint8_t *data;
  size_t size, pos;
  FILE *out;
  size_t written;
} MemFile;

static int mem_read(struct mspack_file *file, void *buffer, int bytes) {
  MemFile *f = (MemFile *)file;
  size_t n = f->size - f->pos;
  if (n > (size_t)bytes) n = (size_t)bytes;
  memcpy(buffer, f->data + f->pos, n);
  f->pos += n;
  return (int)n;
}
static int mem_write(struct mspack_file *file, void *buffer, int bytes) {
  MemFile *f = (MemFile *)file;
  if (fwrite(buffer, 1, (size_t)bytes, f->out) != (size_t)bytes) return -1;
  f->written += (size_t)bytes;
  return bytes;
}
static void *mem_alloc(struct mspack_system *self, size_t bytes) {
  (void)self;
  return calloc(bytes, 1);
}
static void mem_free(void *p) { free(p); }
static void mem_copy(void *src, void *dest, size_t bytes) { memcpy(dest, src, bytes); }

int main(int argc, char **argv) {
  if (argc != 3) {
    fprintf(stderr, "usage: aw_xmem_lzx <stream file> <output file>\n");
    return 2;
  }
  FILE *in = fopen(argv[1], "rb");
  if (!in) {
    fprintf(stderr, "cannot open %s\n", argv[1]);
    return 2;
  }
  fseek(in, 0, SEEK_END);
  size_t size = (size_t)ftell(in);
  fseek(in, 0, SEEK_SET);
  uint8_t *raw = malloc(size ? size : 1);
  if (!raw || fread(raw, 1, size, in) != size) {
    fprintf(stderr, "cannot read %s\n", argv[1]);
    return 2;
  }
  fclose(in);

  /* The blocks' data in place, their sizes summed. */
  size_t pos = 0, packed = 0, blocks = 0;
  uint64_t unpacked = 0;
  while (pos + 2 <= size) {
    size_t out_size = 0x8000, in_size;
    if (raw[pos] == 0xFF) {
      if (pos + 5 > size) break;
      out_size = (size_t)raw[pos + 1] << 8 | raw[pos + 2];
      in_size = (size_t)raw[pos + 3] << 8 | raw[pos + 4];
      pos += 5;
    } else {
      in_size = (size_t)raw[pos] << 8 | raw[pos + 1];
      pos += 2;
    }
    if (!in_size) break;
    if (pos + in_size > size) {
      fprintf(stderr, "block %zu runs past the end of the stream\n", blocks);
      return 1;
    }
    memmove(raw + packed, raw + pos, in_size);
    packed += in_size;
    pos += in_size;
    unpacked += out_size;
    ++blocks;
  }

  FILE *out = fopen(argv[2], "wb");
  if (!out) {
    fprintf(stderr, "cannot write %s\n", argv[2]);
    return 2;
  }
  struct mspack_system sys;
  memset(&sys, 0, sizeof(sys));
  sys.read = mem_read;
  sys.write = mem_write;
  sys.alloc = mem_alloc;
  sys.free = mem_free;
  sys.copy = mem_copy;
  MemFile src = {raw, packed, 0, NULL, 0}, dst = {NULL, 0, 0, out, 0};
  struct lzxd_stream *lzx = lzxd_init(&sys, (struct mspack_file *)&src, (struct mspack_file *)&dst, 19, 0, 0x8000,
                                      (off_t)unpacked, 0);
  if (!lzx) {
    fprintf(stderr, "lzxd_init failed\n");
    return 1;
  }
  const int err = lzxd_decompress(lzx, (off_t)unpacked);
  lzxd_free(lzx);
  fclose(out);
  printf("blocks %zu in %zu out %zu\n", blocks, packed, dst.written);
  if (err != MSPACK_ERR_OK) {
    fprintf(stderr, "lzxd_decompress: error %d after %zu of %llu bytes\n", err, dst.written,
            (unsigned long long)unpacked);
    return 1;
  }
  return 0;
}
