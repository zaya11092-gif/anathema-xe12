/*
 * The answers AnathemaAMFI gives through the kernel's AMFI interface table (amfi_iface.c installs them): plain C, also
 * built on the host by tests/amfi_rules_test.c, which supplies the kernel functions declared below.
 */
#ifndef ANX_AMFI_RULES_H
#define ANX_AMFI_RULES_H
#include <stdint.h>
#include <stddef.h>

struct proc;
struct cs_blob;

/* the kernel's (KDK symbol table; xnu-12377 bsd/kern/ubc_subr.c, kern_cs.c) */
#ifdef __cplusplus
extern "C" {
#endif
extern struct cs_blob *ubc_cs_blob_get(void *vp, int cputype, int cpusubtype, long long offset);
extern int csproc_get_platform_binary(struct proc *p);
extern int csblob_get_platform_binary(struct cs_blob *blob);
extern const uint8_t *csblob_get_addr(struct cs_blob *blob);
extern unsigned long csblob_get_size(struct cs_blob *blob);
extern const uint8_t *csblob_get_code_directory(struct cs_blob *blob);
extern void *csblob_os_entitlements_get(struct cs_blob *blob);
extern void csblob_os_entitlements_set(struct cs_blob *blob, void *entitlements);
/* ents_object.cpp: an empty dictionary (retained), an empty array put into it under `key` (the dictionary's), a string of
 * len bytes added to that array (0, or -1: no memory or too long), and the release */
#define ANX_RIGHT_MAX 64
extern void *anx_rights_new(void);
extern void *anx_rights_list(void *dict, const char *key);
extern int anx_right_true(void *dict, const char *key);
extern int anx_right_add(void *list, const char *s, size_t len);
extern void anx_object_release(void *object);
/* slot 0x8 (OSEntitlements_asdict): a deep copy of a blob's entitlement object, retained, or 0 */
extern void *anx_ents_asdict(void *object);
/* AnathemaAMFI.cpp: the value of `key` in the XML dictionary (n bytes, not terminated), retained, or 0 */
extern void *anx_xml_copy_value(const char *xml, size_t n, const char *key);

/* set once before the table is installed: AnathemaAMFI marks trust cache code platform this boot (anx_tc_platform not
 * off and a list loaded). Off: every signature keeps PLATFORM and the team id it names, as without the mark. */
extern int anx_rules_platform_mark;
/* boot argument anx_ents (0: no program's rights reach tccd, as before), and what was counted */
extern int anx_rules_ents_object;
extern uint64_t anx_ents_filled, anx_ents_malformed;

/* OSEntitlementsInterface (xnu libkern/libkern/amfi/amfi.h), 0 = held */
int anx_ent_bool(struct proc *p, const char *key);                      /* slot 0x1c8 */
int anx_ent_string(struct proc *p, const char *key, const char *value); /* slot 0x1d8 */
int anx_ent_object(struct proc *p, const char *key, void **out);         /* slot 0x1e8 */
/* slot 0x1a8, called by _ubc_cs_blob_add on the blob it builds: validation category, the team id rule and the passed rights */
int anx_adjust_context(void *ents, struct cs_blob *blob);
/* the team id rule on its own: clears the CodeDirectory's team id when no CMS backs it; 1 if it did */
int anx_drop_unbacked_team_id(const uint8_t *sb, uint64_t n, uint8_t *cd);

/* xnu CS_VALIDATION_CATEGORY_* (osfmk/kern/cs_blobs.h) */
#define ANX_CAT_PLATFORM 1
#define ANX_CAT_NONE 10
#ifdef __cplusplus
}
#endif
#endif
