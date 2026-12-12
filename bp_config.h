#ifndef BP_CONFIG_H
#define BP_CONFIG_H
#include <string.h>
#include "nv.h"
typedef struct { unsigned magic; char up[33], uk[64], ap[33], ak[64]; } bp_conf;
extern bp_conf bp_live;
#define BP_MAGIC 0x42504331u
#define BP_KEY 0x5BA2
static inline int bp_valid(const bp_conf *v) {
 return v->magic==BP_MAGIC && memchr(v->up,0,33) && memchr(v->ap,0,33) &&
 memchr(v->uk,0,64) && memchr(v->ak,0,64) && v->up[0] && v->ap[0] &&
 (!v->uk[0] || strlen(v->uk)>=8) && strlen(v->ak)>=8;
}
#endif

