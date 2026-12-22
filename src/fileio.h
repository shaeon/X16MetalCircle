/* fileio.h - x16 file layer: SD image through imgcache, other files in RAM */
#ifndef X16METAL_FILEIO_H
#define X16METAL_FILEIO_H
#include "imgcache.h"
#ifdef __cplusplus
extern "C" {
#endif
/* Route x16open(path, ...) for exactly this path to the cache (the SD image). */
void fileio_register_image(const char *path, imgcache_t *cache);
void fileio_unregister_image(void);
/* hand a malloc()ed buffer to the next x16open(path,"rb"); takes ownership */
void fileio_stage_mem(const char *path, uint8_t *data, size_t size);
#ifdef __cplusplus
}
#endif
#endif
