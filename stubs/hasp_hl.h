/* Stub header for Aladdin HASP HL licensing SDK.
   Used by CheckHASP() in PRO builds (#ifdef PRO). hasp_login() always reports
   "no key present", so CheckHASP() takes its unprotected path and returns TRUE
   (the same behaviour as an unprotected TSReaderPro with no dongle attached). */

#ifndef HASP_HL_H_STUB
#define HASP_HL_H_STUB

typedef unsigned long hasp_handle_t;
typedef unsigned long hasp_feature_t;
typedef unsigned long hasp_status_t;
typedef unsigned long hasp_size_t;
typedef unsigned long hasp_fileid_t;
typedef unsigned __int64 hasp_time_t;
typedef const void * hasp_vendor_code_t;

#define HASP_STATUS_OK              0
#define HASP_HASP_NOT_FOUND         7

#define HASP_PROGNUM_DEFAULT_FID    0xFFFF0000UL
#define HASP_PROGNUM_OPT_NO_REMOTE  0x00008000UL
#define HASP_FILEID_MAIN            0xFFF0UL

static __inline hasp_status_t hasp_login(hasp_feature_t f, hasp_vendor_code_t vc, hasp_handle_t * h)
{ (void)f; (void)vc; if (h) *h = 0; return HASP_HASP_NOT_FOUND; }
static __inline hasp_status_t hasp_logout(hasp_handle_t h)
{ (void)h; return HASP_STATUS_OK; }
static __inline hasp_status_t hasp_get_size(hasp_handle_t h, hasp_fileid_t id, hasp_size_t * s)
{ (void)h; (void)id; if (s) *s = 0; return HASP_HASP_NOT_FOUND; }
static __inline hasp_status_t hasp_read(hasp_handle_t h, hasp_fileid_t id, hasp_size_t o, hasp_size_t l, void * b)
{ (void)h; (void)id; (void)o; (void)l; (void)b; return HASP_HASP_NOT_FOUND; }
static __inline hasp_status_t hasp_write(hasp_handle_t h, hasp_fileid_t id, hasp_size_t o, hasp_size_t l, const void * b)
{ (void)h; (void)id; (void)o; (void)l; (void)b; return HASP_HASP_NOT_FOUND; }
static __inline hasp_status_t hasp_encrypt(hasp_handle_t h, void * b, hasp_size_t l)
{ (void)h; (void)b; (void)l; return HASP_HASP_NOT_FOUND; }
static __inline hasp_status_t hasp_decrypt(hasp_handle_t h, void * b, hasp_size_t l)
{ (void)h; (void)b; (void)l; return HASP_HASP_NOT_FOUND; }
static __inline hasp_status_t hasp_get_rtc(hasp_handle_t h, hasp_time_t * t)
{ (void)h; if (t) *t = 0; return HASP_HASP_NOT_FOUND; }

#endif /* HASP_HL_H_STUB */
