/* Stub header for the proprietary FVD MPEG-4/H.264 decoder SDK (not in the repo).
   Only used by charting.c (PRO) for the H.264 "Video Composition Chart".
   Fvd_New_Decoder() returns NULL, so InputH264VideoCompositionESData() returns
   early and that one chart simply shows no H.264 picture types. */

#ifndef FVD_MP4_H_STUB
#define FVD_MP4_H_STUB

typedef struct _FVD_VIDEO_DEC FVD_VIDEO_DEC;   /* opaque */

typedef enum { FVD_ERROR_NONE = 0, FVD_ERROR_NOT_AVAILABLE = -1 } FVD_ERROR_CODE;

typedef struct { int Coding; int Width; int Height; } FVD_PIC;

#define FVD_MPEG4_H264            1
#define FVD_CMD_NO_FILTER         1
#define FVD_CMD_CPU               2
#define FVD_CMD_GET_ERROR_STATUS  3
#define FVD_CPU_DETECT            0

static __inline FVD_VIDEO_DEC * Fvd_New_Decoder(int nType) { (void)nType; return 0; }
static __inline void Fvd_Delete_Decoder(FVD_VIDEO_DEC * d) { (void)d; }
static __inline int  Fvd_Dec_Set_Param(FVD_VIDEO_DEC * d, int cmd, int a, int b) { (void)d; (void)cmd; (void)a; (void)b; return 0; }
static __inline int  Fvd_Dec_Get_Param(FVD_VIDEO_DEC * d, int cmd) { (void)d; (void)cmd; return FVD_ERROR_NOT_AVAILABLE; }
static __inline int  Fvd_Dec_Decode(FVD_VIDEO_DEC * d, const unsigned char * p, int n) { (void)d; (void)p; (void)n; return -1; }
static __inline int  Fvd_Dec_Has_Pending_Frames(FVD_VIDEO_DEC * d) { (void)d; return 0; }
static __inline void Fvd_Dec_Consume_Frame(FVD_VIDEO_DEC * d, FVD_PIC * pic) { (void)d; if (pic) pic->Coding = 0; }

#endif /* FVD_MP4_H_STUB */
