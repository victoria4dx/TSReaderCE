// mdfilters_ce.h - which plugin gets which packets (TSReader CE)
#ifndef MDFILTERS_CE_H
#define MDFILTERS_CE_H

#define MAX_MD_FILTERS 4096

// Like Extern_Stream_DLL. The result only counts for a filter with MD_PID_REPLACE
typedef int (* MDFILTER_CALLBACK)(int nFilterID, int nLength, unsigned char * pData);

// The PID of a filter. With 0x8000 the plugin gets the whole packet, without it what is behind the first 4 bytes. These get all packets of
// a block at once:
#define MD_PID_REPLACE 0x9fff			// the plugin may change them, and returns the new length. 0: nothing is left
#define MD_PID_ALL 0x2000				// a copy
#define MD_PID_ALL_RAW 0xa000			// the same

// Any thread. Returns the number of the filter, always a new one, or 0
int MDFilters_Start(int nPlugin, int nFilterID, int nPID, MDFILTER_CALLBACK Callback);
// Any thread. The parser thread may be in the callback, and comes back from it later
BOOL MDFilters_Stop(int nNumber);
void MDFilters_StopPlugin(int nPlugin);

// Parser thread. MDFilters_Block() first, for the plugins that take all packets. Returns TRUE if the data was changed; *pnSize and
// *pnPacketLength are the new ones then. nCapacity: of the buffer
BOOL MDFilters_Block(BYTE * pData, int * pnSize, int * pnPacketLength, int nCapacity);
void MDFilters_Packet(int nPID, const BYTE * pPacket, int nPacketLength);

#endif
