/* SPDX-License-Identifier: MIT */
#include "attach_plan.h"

/* Player addresses and names: rbp 1.26. AUDIO holds what DjEngineIF::audioDeviceIOCallback (core 3) reaches:
 * PlayEngine::sync calls the Link hooks and Player::update calls the time stretch.
 * IsAbleDeckSelect and GetDevSetWaveFormColor are the two functions the loader's patched player has replaced in its
 * file.
 *
 * The player must be right with the first N words of a group for every N: it can run in between (hot_hook.h). Every
 * hook has its way to the stock code before the first word, and one that stands alone is right by itself. The others:
 * - DATABASE: edb_dyn_Select last. It is the only one that makes the row sets the others know; without them the player
 *   would get one. In classic LOAD the menu's choice comes before what adds rows to the menu.
 * - TRACKS: nothing keeps anything before a whole file was copied after createSourceInputStream was hooked.
 *   0x13951c before 0xa9374, which asks it.
 * - USB: a stop that was seen but whose unmount is still the player's own ends like any other: the mount is gone.
 * - SCREEN: unlock (0x1656c4) before lock (0x156958): lock alone would open a frame that nobody closes. The window
 *   event entry, which starts the drawing side, last.
 * - AUDIO: unload before load: load alone would leave a deck with a track that is gone. unload ignores what load did
 *   not see. getStreamAt and operate do nothing before load has named a reader. The Link hooks only answer for
 *   DECK 3/4, which a running player does not have.
 * verify_attach.py checks these pairs. */
const struct xz_attach_row xz_attach_rows[] = {
    {0x3286c0, XZ_ATTACH_FILES, "FNS_tkfRpcIncomingData"},
    {0x334398, XZ_ATTACH_FILES, "FNS_tkfMountProcedureUmnt"},
    {0x3344ec, XZ_ATTACH_FILES, "FNS_tkfMountProcedureUmntAll"},
    {0x2591e0, XZ_ATTACH_FILES, "JogCpuCom::assemble"},

    {0x374390, XZ_ATTACH_DATABASE, "edb_dyn_GetNextRow"},
    {0x374428, XZ_ATTACH_DATABASE, "edb_dyn_GetColumnValue"},
    {0x36d064, XZ_ATTACH_DATABASE, "TERowGetPickledColumn2"},
    {0x37413c, XZ_ATTACH_DATABASE, "edb_dyn_CloseRowSet"},
    {0x10b35c, XZ_ATTACH_DATABASE, "DBSMain_OnHistoryCmd"},
    {0x12a130, XZ_ATTACH_DATABASE, "UpdatePrepare"},
    {0x373a7c, XZ_ATTACH_DATABASE, "edb_dyn_Select"},
    {0x0be400, XZ_ATTACH_DATABASE, "Total_MainLoadMessageProc"},
    {0x172264, XZ_ATTACH_DATABASE, "SendMbx"},
    {0x21addc, XZ_ATTACH_DATABASE, "GetLoadedMusicData"},
    {0x2028a0, XZ_ATTACH_DATABASE, "SelectTrackLoadMenu"},
    {0x171fd0, XZ_ATTACH_DATABASE, "SetMbxComExtListHeader"},
    {0x20594c, XZ_ATTACH_DATABASE, "SendTrackLoadMenu"},

    {0x039840, XZ_ATTACH_TRACKS, "ReaderImpl::createSourceInputStream"},
    {0x0326e8, XZ_ATTACH_TRACKS, "LocalInputStream::read"},
    {0x0d1d3c, XZ_ATTACH_TRACKS, "UiBrowseComm_ConvInfoListToDeckList"},
    {0x0a761c, XZ_ATTACH_TRACKS, "TotalCueWave_CueWaveCashWrite_Ex_Wave"},
    {0x0a904c, XZ_ATTACH_TRACKS, "Pub_Total_GetMusicMaxTime_mSec"},
    {0x0d174c, XZ_ATTACH_TRACKS, "UiBrowseComm_SetPlayTitleLine"},
    {0x13a470, XZ_ATTACH_TRACKS, "CmnFunc_CmnInfo_SetWaveClearRequest"},
    {0x13a7f4, XZ_ATTACH_TRACKS, "CmnFunc_CmnInfo_SetEx_WaveClearRequest"},
    {0x13951c, XZ_ATTACH_TRACKS, "CmnFunc_CmnInfo_GetLocalNowPlayLoadMusic"},
    {0x139bf0, XZ_ATTACH_TRACKS, "CmnFunc_CmnInfo_GetLocalNowPlayMusicID_PlNo"},
    {0x139c0c, XZ_ATTACH_TRACKS, "CmnFunc_CmnInfo_GetLocalNowPlayMusicID_DevKind"},
    {0x139c28, XZ_ATTACH_TRACKS, "CmnFunc_CmnInfo_GetLocalNowPlayMusicID_BrowseKind"},
    {0x0a9374, XZ_ATTACH_TRACKS, "Pub_Total_GetNowPlayDeviceSelect"},

    {0x254628, XZ_ATTACH_USB, "PlayerSkeleton::unload"},
    {0x29fd9c, XZ_ATTACH_USB, "UsbStorageManager::onUsbStopKey"},
    {0x255210, XZ_ATTACH_USB, "PlayerSkeleton::mute"},
    {0x2555a8, XZ_ATTACH_USB, "PlayerSkeleton::notifyMediaDisconnect"},
    {0x2547f8, XZ_ATTACH_USB, "PlayerSkeleton::emergency"},
    {0x29c5a0, XZ_ATTACH_USB, "UsbStorageManager::notify_usb_remove"},
    {0x29d6f4, XZ_ATTACH_USB, "UsbStorageManager::request_usb_stop(IDataSet*)"},
    {0x29e8b4, XZ_ATTACH_USB, "UsbStorageManager::request_usb_stop()"},
    {0x29e248, XZ_ATTACH_USB, "UsbStorageManager::notify_rec_complete"},
    {0x4b5b34, XZ_ATTACH_USB, "umount2, the player's import"},
    {0x4b5b78, XZ_ATTACH_USB, "umount, the player's import"},

    {0x1656c4, XZ_ATTACH_SCREEN, "DS_Task_UnlockWindow"},
    {0x156958, XZ_ATTACH_SCREEN, "DS_GR_LockWindow"},
    {0x1576a0, XZ_ATTACH_SCREEN, "DS_GR_DestroyWindow"},
    {0x147f08, XZ_ATTACH_SCREEN, "ui_com_DrawCautionStatus"},
    {0x146fcc, XZ_ATTACH_SCREEN, "ui_com_DrawCautionBrowse"},
    {0x1fab28, XZ_ATTACH_SCREEN, "ui_PlayMode_Wave_SetUpData"},
    {0x15cca8, XZ_ATTACH_SCREEN, "DS_HW_SetWindowColor"},
    {0x15c92c, XZ_ATTACH_SCREEN, "DS_HW_SetWindowOption"},
    {0x159ad4, XZ_ATTACH_SCREEN, "DS_HW_Core_Surface_DrawImage"},
    {0x1594d8, XZ_ATTACH_SCREEN, "DS_HW_Core_Surface_FillRectangle"},
    {0x15a62c, XZ_ATTACH_SCREEN, "DS_HW_Core_Surface_DrawText"},
    {0x15df68, XZ_ATTACH_SCREEN, "DS_HW_DrawWString"},
    {0x207a70, XZ_ATTACH_SCREEN, "FONT_GetCharGlyph"},
    {0x157cc0, XZ_ATTACH_SCREEN, "GS_DEFAULT_GetGamma"},
    {0x236270, XZ_ATTACH_SCREEN, "ui_ListBrowse_SetText"},
    {0x13ad0c, XZ_ATTACH_SCREEN, "CmnFunc_CmnInfo_GetDevSetWaveFormColor"},
    {0x3ea45c, XZ_ATTACH_SCREEN, "window event table entry"},

    {0x2628b4, XZ_ATTACH_KEYS, "TouchPanelHandler::solveCoordToKey"},
    {0x2eae50, XZ_ATTACH_KEYS, "IKeyManager::onKey"},
    {0x28bac4, XZ_ATTACH_KEYS, "PlayerInnards::onKey_MasterTempo"},
    {0x0df994, XZ_ATTACH_KEYS, "UiKey_Link"},
    {0x0e0a50, XZ_ATTACH_KEYS, "UiKey, the library button"},
    {0x0e15b0, XZ_ATTACH_KEYS, "UiKey_EncoderRotate"},
    {0x0dec08, XZ_ATTACH_KEYS, "UiKey_EncoderPush"},
    {0x479090, XZ_ATTACH_KEYS, "key table entry: PlayerInnards::onPhysicalKey"},
    {0x478d3c, XZ_ATTACH_KEYS, "key table entry: Player::checkLedStat"},
    {0x17c58c, XZ_ATTACH_KEYS, "UpdateTrafficLightKeySet"},
    {0x27a3f4, XZ_ATTACH_KEYS, "PcControlViewServer::handleIncomingMidiMessage"},
    {0x0e8194, XZ_ATTACH_KEYS, "UiHid_DetailedWaveform_Clear"},
    {0x0e8604, XZ_ATTACH_KEYS, "UiHid_DetailedWaveform_Discard_Info"},
    {0x0e52d0, XZ_ATTACH_KEYS, "UiHid_ProcReceiveData"},
    {0x0d9fb8, XZ_ATTACH_KEYS, "IsAbleDeckSelect"},
    {0x4b5810, XZ_ATTACH_KEYS, "sendto, the player's import"},
    {0x4b5690, XZ_ATTACH_KEYS, "recvfrom, the player's import"},

    {0x0348dc, XZ_ATTACH_AUDIO, "PcmReader::unload"},
    {0x034ba0, XZ_ATTACH_AUDIO, "PcmReader::load"},
    {0x08fd5c, XZ_ATTACH_AUDIO, "TimeStretch::getStreamAt"},
    {0x076284, XZ_ATTACH_AUDIO, "TimeStretchManager::operate"},
    {0x059f70, XZ_ATTACH_AUDIO, "SyncMgr::sync"},
    {0x0532c0, XZ_ATTACH_AUDIO, "LinkInfoMgr::getLinkPlayerInfo"},
    {0x053140, XZ_ATTACH_AUDIO, "LinkInfoMgr::getLinkBeatInfoSet"},
    {0x0531d8, XZ_ATTACH_AUDIO, "LinkInfoMgr::setLinkPlayerInfo"},
    {0x053090, XZ_ATTACH_AUDIO, "LinkInfoMgr::setLinkBeatInfoSet"},
    {0x0597c8, XZ_ATTACH_AUDIO, "SyncMaster::setMasterOn"},
};
const unsigned xz_attach_row_count = sizeof xz_attach_rows / sizeof xz_attach_rows[0];

int xz_attach_place_of(uint32_t address)
{
    unsigned first = 0;
    for (unsigned i = 0; i < xz_attach_row_count; i++) {
        if (i && xz_attach_rows[i].group != xz_attach_rows[i - 1].group) first = i;
        if (xz_attach_rows[i].address == address) return xz_attach_rows[i].group * 256 + (int)(i - first);
    }
    return -1;
}

const char *xz_attach_group_name(unsigned group)
{
    static const char *const names[XZ_ATTACH_GROUPS] = {"files", "database", "tracks", "usb", "screen", "keys", "audio"};
    return group < XZ_ATTACH_GROUPS ? names[group] : "?";
}
