// remote_ce.h - the part of the remote control in this program (TSReader CE)
//
// A named pipe that only the same Windows user can open. TSReaderRemote.exe connects to it for the devices that have been paired,
// see TSReader_Remote/PROTOCOL.md. Nothing in here listens on the network
#ifndef REMOTE_CE_H
#define REMOTE_CE_H

#define WM_REMOTE (WM_USER + 19)		// to the main window: a request, lParam belongs to remote_ce.c

BOOL Remote_IsUnattended(char * szCommandLine);	// -remote: nobody is there to answer questions
void Remote_Start();					// thread of the window, before the source is loaded
void Remote_Stop();						// at the end of the program
void Remote_Request(LPARAM lParam);		// WM_REMOTE
void Remote_Selected(int nPMTIndex, int nPID);	// nPID 0: the program
void Remote_NewMux();					// any thread
void Remote_ShowHost(HWND hWnd);		// opens the window of TSReaderRemote.exe

#endif
