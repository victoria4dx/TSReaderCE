// helper_257.h - functions of the source helper ported from TSReader 2.8.57
#ifndef HELPER_257_H
#define HELPER_257_H

BOOL LoadSatellitesXML();
void SizeSatelliteLists(HWND hDlg);
void RestoreSatelliteWindow(HWND hDlg);
void SaveSatelliteWindow(HWND hDlg);

// TSReader_SourceHelper.c
int __cdecl SortMuxCompareFunction(const void *elem1, const void *elem2);
void SortSatelliteList();

#endif
