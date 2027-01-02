cmake_minimum_required(VERSION 3.24)

project(reolink-client
    VERSION 0.4.5
    DESCRIPTION "Native Linux client for Reolink cameras and NVRs"
    LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

find_package(Qt6 6.8 REQUIRED COMPONENTS
    Core Gui Widgets Qml Quick QuickControls2 Sql Multimedia Concurrent Network DBus LinguistTools Test ShaderTools)
qt_standard_project_setup(REQUIRES 6.8)

find_package(PkgConfig REQUIRED)
pkg_check_modules(FFMPEG REQUIRED IMPORTED_TARGET
    libavformat libavcodec libavutil libswscale libswresample)
pkg_check_modules(CURL REQUIRED IMPORTED_TARGET libcurl)
pkg_check_modules(SECRET REQUIRED IMPORTED_TARGET libsecret-1)
# LZ4: the faster (zip) recording/event search replies (wire 808/809).
pkg_check_modules(LZ4 REQUIRED IMPORTED_TARGET liblz4)
# Echo cancelling for two-way talk's returned audio (optional: without it the
# camera's microphone plays unprocessed). 1.x and 2.x differ only in how the
# object is owned; the Flatpak runtime has 2.x.
pkg_check_modules(WEBRTC_APM IMPORTED_TARGET webrtc-audio-processing-1)
if(NOT WEBRTC_APM_FOUND)
    pkg_check_modules(WEBRTC_APM IMPORTED_TARGET webrtc-audio-processing-2)
    if(WEBRTC_APM_FOUND)
        set(WEBRTC_APM_V2 TRUE)
    endif()
endif()
# The UID page's QR code (optional: without it the page shows the UID only).
pkg_check_modules(QRENCODE IMPORTED_TARGET libqrencode)

# Both are optional for a build of your own, but a release without them would
# quietly lack the feature: the packages turn this on.
option(RL_REQUIRE_ALL_FEATURES "Fail when an optional library is missing" OFF)
if(RL_REQUIRE_ALL_FEATURES AND NOT WEBRTC_APM_FOUND)
    message(FATAL_ERROR "webrtc-audio-processing (1.x or 2.x) not found")
endif()
if(RL_REQUIRE_ALL_FEATURES AND NOT QRENCODE_FOUND)
    message(FATAL_ERROR "libqrencode not found")
endif()

# ---------------------------------------------------------------------------
# Core library: protocol, storage, media — everything testable without a GUI
# ---------------------------------------------------------------------------
add_library(reolink_core STATIC
    src/core/Log.h src/core/Log.cpp
    src/core/Language.h src/core/Language.cpp
    src/core/Paths.h src/core/Paths.cpp
    src/core/Database.h src/core/Database.cpp
    src/core/CredentialStore.h src/core/CredentialStore.cpp
    src/core/Notifier.h src/core/Notifier.cpp
    src/core/Updater.h src/core/Updater.cpp
    src/core/SingleInstance.h src/core/SingleInstance.cpp
    src/protocol/Json.h
    src/protocol/ReolinkApi.h src/protocol/ReolinkApi.cpp
    src/protocol/ReolinkHttpClient.h src/protocol/ReolinkHttpClient.cpp
    src/protocol/BcCrypto.h src/protocol/BcCrypto.cpp
    src/protocol/BcLoginStatus.h src/protocol/BcLoginGuard.h src/protocol/BcLoginGuard.cpp
    src/protocol/BcFrame.h src/protocol/BcFrame.cpp
    src/protocol/BaichuanClient.h src/protocol/BaichuanClient.cpp
    src/protocol/BaichuanControl.h src/protocol/BaichuanControl.cpp
    src/protocol/BcRpc.h src/protocol/BcRpc.cpp
    src/protocol/BaichuanPtz.h src/protocol/BaichuanPtz.cpp
    src/protocol/BaichuanPtzPatrol.cpp
    src/protocol/BaichuanSettings.h src/protocol/BaichuanSettings.cpp
    src/protocol/BaichuanFeatures.h src/protocol/BaichuanFeatures.cpp
    src/protocol/BaichuanFeaturesInternal.h src/protocol/BaichuanFeaturesCamera.cpp
    src/protocol/BaichuanFeaturesPolygonMask.cpp src/protocol/BaichuanFeaturesChannels.cpp
    src/protocol/BaichuanFeaturesAlerts.cpp src/protocol/BaichuanFeaturesSystem.cpp src/protocol/BaichuanFeaturesDiagnostics.cpp
    src/protocol/BaichuanFeaturesIo.cpp src/protocol/BaichuanFeaturesSnmp.cpp src/protocol/BaichuanFeaturesRecEnc.cpp src/protocol/BaichuanFeaturesWifiAp.cpp src/protocol/BaichuanFeaturesHubIpcWifi.cpp src/protocol/BaichuanFeaturesRepeater.cpp src/protocol/BaichuanFeaturesFloodlightV2.cpp src/protocol/BaichuanFeaturesWebhook.cpp src/protocol/BaichuanFeaturesSceneAlarm.cpp
    src/protocol/BaichuanFeaturesStorage.cpp
    src/protocol/BaichuanFeaturesSmartAi.cpp
    src/protocol/BaichuanFeaturesStreams.cpp
    src/protocol/BaichuanFeaturesAudio.cpp
    src/protocol/BaichuanFeaturesTrack.cpp
    src/protocol/BaichuanPtzFocus.cpp
    src/protocol/BaichuanPtzZoom.cpp
    src/protocol/BaichuanPanorama.h src/protocol/BaichuanPanorama.cpp
    src/protocol/BaichuanFeaturesRecord.cpp src/protocol/BaichuanFeaturesTamper.cpp
    src/protocol/BaichuanFeaturesHomeKit.cpp
    src/protocol/BaichuanFeaturesFlow.cpp
    src/protocol/BaichuanFeaturesSport.cpp
    src/protocol/BaichuanFeaturesAiSample.cpp
    src/protocol/BaichuanFeaturesEventLog.cpp src/protocol/BaichuanEventLogClusters.cpp
    src/protocol/BaichuanFeaturesAccessUser.cpp
    src/protocol/BaichuanFeaturesAiSummary.cpp
    src/protocol/BaichuanFeaturesPowerMode.cpp
    src/protocol/BaichuanFeaturesPreRecord.cpp
    src/protocol/BaichuanFeaturesPhoto.cpp src/protocol/BaichuanFeaturesRecDelete.cpp
    src/protocol/BaichuanFeaturesCover.cpp
    src/protocol/BaichuanFeaturesBattery.cpp
    src/protocol/BaichuanFeaturesPir.cpp src/protocol/BaichuanFeaturesDcOutput.cpp
    src/protocol/BaichuanFeaturesIotLink.cpp
    src/protocol/BaichuanFeaturesWhiteLed.cpp
    src/protocol/BaichuanFeaturesSceneMode.cpp
    src/protocol/BaichuanFeaturesSleep.cpp
    src/protocol/BaichuanFeaturesIfttt.cpp
    src/protocol/BaichuanFeaturesLens.cpp
    src/protocol/BaichuanFeaturesBatteryPower.cpp
    src/protocol/BaichuanFeaturesBatteryPack.cpp
    src/protocol/BaichuanFeaturesBatteryStats.cpp
    src/protocol/BaichuanFeaturesExpansion.cpp
    src/protocol/BaichuanFeaturesChime.cpp
    src/protocol/BaichuanFeaturesGates.cpp
    src/protocol/BaichuanFeaturesDetect.cpp
    src/protocol/BaichuanTalk.h src/protocol/BaichuanTalk.cpp
    src/protocol/BaichuanRecording.h src/protocol/BaichuanRecording.cpp src/protocol/BaichuanFileInfoList.cpp
    src/protocol/BaichuanReplayV2.h src/protocol/BaichuanReplayV2.cpp
    src/protocol/BaichuanSession.h src/protocol/BaichuanSession.cpp
    src/protocol/BaichuanAlarmReport.h src/protocol/BaichuanAlarmReport.cpp
    src/protocol/TinyXml.h src/protocol/TinyXml.cpp
    src/device/DeviceManager.h src/device/DeviceManager.cpp src/device/DeviceManagerAudio.cpp src/device/DeviceManagerFirmware.cpp src/device/DeviceManagerDataMigrate.cpp src/device/DeviceManagerDiagnostics.cpp
    src/device/DeviceManagerTrack.cpp
    src/device/DetectionEdges.h src/device/DetectionEdges.cpp
    src/device/DeviceManagerAlarmPush.cpp
    src/device/PendingJobs.h src/device/HostWriteQueue.h src/device/HostSessionLimit.h src/device/HostReadQueue.h src/device/ReadFailure.h
    src/device/PlaybackSearchGate.h src/device/PlaybackSearchGate.cpp
    src/device/DeviceManagerCovers.cpp
    src/device/DeviceImage.h
    src/device/DeviceManagerPtzPush.cpp src/device/DeviceManagerSport.cpp
    src/device/DeviceManagerAiSample.cpp
    src/device/DeviceManagerEventLog.cpp
    src/device/DeviceManagerAiSummary.cpp
    src/device/DeviceManagerExpansion.cpp
    src/device/DeviceManagerChime.cpp
    src/device/DeviceManagerChannels.cpp
    src/device/DeviceManagerBattery.cpp
    src/device/DeviceManagerPtzCalib.cpp
    src/device/DeviceManagerPtzFocus.cpp
    src/device/DeviceManagerPtzZoom.cpp
    src/device/DeviceManagerTrackMask.cpp
    src/device/DeviceManagerPrivacyMode.cpp
    src/device/DeviceManagerPrivacyState.cpp
    src/device/DeviceManagerStreamAuth.cpp
    src/device/DeviceManagerMotionTrack.cpp
    src/device/DeviceManagerPtzPresets.cpp
    src/device/NativePtzLink.h src/device/NativePtzLink.cpp
    src/device/BcHostSession.h src/device/BcHostSession.cpp
    src/device/BcSearch.h src/device/BcSearch.cpp
    src/device/BcJobSession.h src/device/BcJobSession.cpp
    src/device/PanoramaLink.h src/device/PanoramaLink.cpp
    src/device/DeviceManagerPanorama.cpp
    src/device/PanoramaStore.h src/device/PanoramaStore.cpp
    src/device/PanoramaSession.h src/device/PanoramaSession.cpp
    src/device/TalkSession.h src/device/TalkSession.cpp
    src/device/DeviceDiscovery.h src/device/DeviceDiscoveryDetail.h src/device/DeviceDiscovery.cpp
    src/device/SavedLayouts.h src/device/SavedLayouts.cpp
    src/device/EventManager.h src/device/EventManager.cpp src/device/EventCameraFilter.h
    src/device/EventManagerClusters.cpp
    src/media/StreamPlayer.h src/media/StreamPlayer.cpp
    src/media/LivePreview.h src/media/LivePreview.cpp
    src/media/LatestFrameSlot.h
    src/media/StreamRetry.h
    src/media/AvFrameVideoBuffer.h src/media/AvFrameVideoBuffer.cpp
    src/media/ClipExporter.h src/media/ClipExporter.cpp
    src/media/TimelapseMedia.h src/media/TimelapseMedia.cpp
    src/media/BcMediaParser.h src/media/BcMediaParser.cpp
    src/media/AiTlv.h src/media/AiTlv.cpp
    src/media/MotionTrack.h src/media/MotionTrack.cpp
    src/media/PanoramaMetadata.h src/media/PanoramaMetadata.cpp
    src/media/PanoramaStitcher.h src/media/PanoramaStitcher.cpp
    src/media/PanoramaCrop.h src/media/PanoramaCrop.cpp
    src/media/AudioFileCodec.h
    src/media/VoiceChanger.h src/media/VoiceChanger.cpp
    src/media/TalkEchoCanceller.h src/media/TalkEchoCanceller.cpp
    src/media/AudioFileCodec.cpp
)
target_include_directories(reolink_core PUBLIC src third_party)
target_link_libraries(reolink_core PUBLIC
    Qt6::Core Qt6::Gui Qt6::Sql Qt6::Multimedia Qt6::Concurrent Qt6::Network Qt6::DBus
    PkgConfig::FFMPEG PkgConfig::CURL PkgConfig::SECRET PkgConfig::LZ4)
if(WEBRTC_APM_FOUND)
    target_link_libraries(reolink_core PRIVATE PkgConfig::WEBRTC_APM)
    target_compile_definitions(reolink_core PRIVATE RL_HAVE_WEBRTC_APM)
    if(WEBRTC_APM_V2)
        target_compile_definitions(reolink_core PRIVATE RL_WEBRTC_APM_V2)
    endif()
endif()
if(QRENCODE_FOUND)
    target_link_libraries(reolink_core PRIVATE PkgConfig::QRENCODE)
    target_compile_definitions(reolink_core PRIVATE RL_HAVE_QRENCODE)
endif()

# ---------------------------------------------------------------------------
# Application
# ---------------------------------------------------------------------------
qt_add_executable(reolink-client src/main.cpp src/ui/TrayIcon.h src/ui/TrayIcon.cpp
    src/ui/Autostart.h src/ui/Autostart.cpp
    src/ui/ToastQueue.h src/ui/ToastQueue.cpp
    src/ui/AppControl.h src/ui/AppControl.cpp
    src/ui/SymbolFonts.h src/ui/SymbolFonts.cpp
    src/ui/WindowExposure.h src/ui/WindowExposure.cpp
    src/ui/TimelineGeometry.h src/ui/TimelineGeometry.cpp
    src/ui/TimelineTrack.h src/ui/TimelineTrack.cpp
    src/ui/SoftwarePicture.h src/ui/SoftwarePicture.cpp)

set(APP_QML_FILES
    src/ui/qml/Main.qml
    src/ui/qml/Theme.qml
    src/ui/qml/components/SideBar.qml
    src/ui/qml/components/LoadingOverlay.qml
    src/ui/qml/components/ResizeHandle.qml
    src/ui/qml/components/NavBar.qml
    src/ui/qml/components/ThemedMenu.qml
    src/ui/qml/components/ThemedMenuItem.qml
    src/ui/qml/components/ThemedMenuSeparator.qml
    src/ui/qml/components/LivePane.qml
    src/ui/qml/components/PlaybackPane.qml
    src/ui/qml/components/EncryptedOverlay.qml
    src/ui/qml/components/PtzPad.qml
    src/ui/qml/components/PtzStick.qml
    src/ui/qml/components/PtzPanel.qml
    src/ui/qml/components/TrackingModel.qml
    src/ui/qml/components/PtzPanorama.qml
    src/ui/qml/components/PtzPanoramaBusy.qml
    src/ui/qml/components/PtzZoomMultiple.qml
    src/ui/qml/components/PinpointGuideOverlay.qml
    src/ui/qml/components/SportsRecordingOverlay.qml
    src/ui/qml/components/Timeline.qml
    src/ui/qml/components/PlaybackThumbnailCard.qml
    src/ui/qml/components/PlaybackFileGrid.qml
    src/ui/qml/components/MonthCalendar.qml
    src/ui/qml/components/SettingRow.qml
    src/ui/qml/components/CardMasonry.qml
    src/ui/qml/components/SettingsCard.qml
    src/ui/qml/components/SettingsItem.qml
    src/ui/qml/components/SettingsSubHeader.qml
    src/ui/qml/components/TimeText.js
    src/ui/qml/components/ZoomPan.js
    src/ui/qml/components/LensZoom.qml
    src/ui/qml/components/ToggleSwitch.qml
    src/ui/qml/components/ActionButton.qml
    src/ui/qml/components/AppDialog.qml
    src/ui/qml/components/AppTextField.qml
    src/ui/qml/components/AppSpinBox.qml
    src/ui/qml/components/AppRadio.qml
    src/ui/qml/components/AppCheckBox.qml
    src/ui/qml/components/AppComboBox.qml
    src/ui/qml/components/CameraComboBox.qml
    src/ui/qml/components/DoorbellOverlay.qml
    src/ui/qml/components/PoppedWindow.qml
    src/ui/qml/components/StreamStatus.qml
    src/ui/qml/components/SavedLayoutWindow.qml
    src/ui/qml/components/CameraPreview.qml
    src/ui/qml/components/LogWindow.qml
    src/ui/qml/components/FisheyeView.qml
    src/ui/qml/pages/LiveViewPage.qml
    src/ui/qml/pages/LiveGrid.js
    src/ui/qml/pages/PlaybackPage.qml
    src/ui/qml/pages/EventsPage.qml
    src/ui/qml/pages/SavedLayoutsPage.qml
    src/ui/qml/pages/DeviceSettingsPage.qml
    src/ui/qml/pages/settings/ActionRow.qml
    src/ui/qml/pages/settings/DetectionSection.qml
    src/ui/qml/pages/settings/DisplaySection.qml
    src/ui/qml/pages/settings/CamerasSection.qml
    src/ui/qml/pages/settings/EmptyCard.qml
    src/ui/qml/pages/settings/EnumRow.qml
    src/ui/qml/pages/settings/GeneralSection.qml
    src/ui/qml/pages/settings/InfoRow.qml
    src/ui/qml/pages/settings/DeviceInfoCard.qml
    src/ui/qml/pages/settings/IoCard.qml
    src/ui/qml/pages/settings/PassengerFlowCard.qml
    src/ui/qml/pages/settings/ExpansionDeviceCard.qml
    src/ui/qml/pages/settings/BatteryPackCard.qml
    src/ui/qml/pages/settings/BatteryRemainCard.qml
    src/ui/qml/pages/settings/ExpansionUpgradeView.qml
    src/ui/qml/pages/settings/ChimeCard.qml
    src/ui/qml/pages/settings/SnmpCard.qml
    src/ui/qml/pages/settings/FileEncryptionCard.qml
    src/ui/qml/pages/settings/PtzSection.qml
    src/ui/qml/pages/settings/SportsModeCard.qml
    src/ui/qml/pages/settings/SportsStatusCard.qml
    src/ui/qml/pages/settings/WifiApCard.qml
    src/ui/qml/pages/settings/HubIpcWifiCard.qml
    src/ui/qml/pages/settings/CameraWifiCard.qml
    src/ui/qml/pages/settings/SmartLinkingSection.qml
    src/ui/qml/pages/settings/SmartLinkEditorDialog.qml
    src/ui/qml/pages/settings/HubSoundLibraryCard.qml
    src/ui/qml/pages/settings/WebhookCard.qml
    src/ui/qml/pages/settings/LightSection.qml
    src/ui/qml/pages/settings/NetworkSection.qml
    src/ui/qml/pages/settings/NotificationsSection.qml
    src/ui/qml/pages/settings/RecordingSection.qml
    src/ui/qml/pages/settings/SliderRow.qml
    src/ui/qml/pages/settings/RangeSliderRow.qml
    src/ui/qml/pages/settings/SoundsSection.qml
    src/ui/qml/pages/settings/HubAudioSection.qml
    src/ui/qml/pages/settings/BatterySection.qml
    src/ui/qml/pages/settings/SceneModeSection.qml
    src/ui/qml/pages/settings/SceneSchedule.js
    src/ui/qml/pages/settings/SceneEditorDialog.qml
    src/ui/qml/pages/settings/SceneScheduleEntryDialog.qml
    src/ui/qml/pages/settings/SleepSchedule.js
    src/ui/qml/pages/settings/SleepScheduleDialog.qml
    src/ui/qml/pages/settings/ArmingRuleDialog.qml
    src/ui/qml/pages/settings/ArmingRulesSection.qml
    src/ui/qml/pages/settings/ArmingTimeDialog.qml
    src/ui/qml/pages/settings/ArmingRules.js
    src/ui/qml/pages/settings/FisheyeCard.qml
    src/ui/qml/pages/settings/BinoStitchCard.qml
    src/ui/qml/pages/settings/CrossCameraSection.qml
    src/ui/qml/pages/aisummary/AiSummary.js
    src/ui/qml/pages/aisummary/AiSummaryMain.qml
    src/ui/qml/pages/aisummary/AiSummaryTypeDetail.qml
    src/ui/qml/pages/aisummary/AiSummaryStorageException.qml
    src/ui/qml/pages/aisummary/AlarmTypeSummaryCard.qml
    src/ui/qml/pages/aisummary/AlarmTrendCard.qml
    src/ui/qml/pages/aisummary/BusyIndicatorRing.qml
    src/ui/qml/pages/aisummary/PeopleGrid.qml
    src/ui/qml/pages/aisummary/PeopleStatisticsAll.qml
    src/ui/qml/pages/aisummary/PeriodStrip.qml
    src/ui/qml/pages/aisummary/PersonEvents.qml
    src/ui/qml/pages/aisummary/SummaryBarChart.qml
    src/ui/qml/pages/aisummary/SummaryLineChart.qml
    src/ui/qml/pages/aisummary/SummaryPieChart.qml
    src/ui/qml/pages/aisummary/WeeklyReport.qml
    src/ui/qml/pages/settings/AlertTrainingDialog.qml
    src/ui/qml/pages/settings/AlertSampleLibraryDialog.qml
    src/ui/qml/pages/settings/AlertSampleDetailDialog.qml
    src/ui/qml/pages/settings/AlertSampleCard.qml
    src/ui/qml/pages/settings/TimedSleepCard.qml
    src/ui/qml/pages/settings/PrivacyModeCard.qml
    src/ui/qml/pages/settings/RepeaterSection.qml
    src/ui/qml/pages/settings/RepeaterSourceDialog.qml
    src/ui/qml/pages/settings/LightHomeSection.qml
    src/ui/qml/pages/settings/LightMdSection.qml
    src/ui/qml/pages/settings/LightAudioSection.qml
    src/ui/qml/pages/settings/LightScheduleDialog.qml
    src/ui/qml/pages/settings/PrivacyPointDialog.qml
    src/ui/qml/pages/settings/PirSection.qml
    src/ui/qml/pages/settings/OutOfViewCard.qml
    src/ui/qml/pages/settings/LightAlarmCard.qml
    src/ui/qml/pages/settings/TimeOfDayRow.qml
    src/ui/qml/pages/settings/CheckListRow.qml
    src/ui/qml/pages/settings/SceneTypeRadioRows.qml
    src/ui/qml/pages/settings/StreamCard.qml
    src/ui/qml/pages/settings/StreamTable.js
    src/ui/qml/pages/settings/DayNightCard.qml
    src/ui/qml/pages/settings/LightShadowRows.qml
    src/ui/qml/pages/settings/StorageSection.qml
    src/ui/qml/pages/settings/NvrRecordSection.qml
    src/ui/qml/pages/settings/SwitchRow.qml
    src/ui/qml/pages/settings/SystemSection.qml
    src/ui/qml/pages/settings/TextRow.qml
    src/ui/qml/pages/settings/TimeSection.qml
    src/ui/qml/pages/settings/UsersSection.qml
    src/ui/qml/dialogs/AddDeviceDialog.qml
    src/ui/qml/dialogs/PropertiesDialog.qml
    src/ui/qml/dialogs/UserEditDialog.qml
    src/ui/qml/dialogs/WebhookCommandDialog.qml
    src/ui/qml/dialogs/WifiApEditDialog.qml
    src/ui/qml/dialogs/HubIpcSwitchWifiDialog.qml
    src/ui/qml/dialogs/ExpansionInfoDialog.qml
    src/ui/qml/dialogs/BatteryPackPairDialog.qml
    src/ui/qml/dialogs/BatteryUidPairDialog.qml
    src/ui/qml/dialogs/ChimeSettingsDialog.qml
    src/ui/qml/dialogs/ChimePairDialog.qml
    src/ui/qml/dialogs/WiredChimeDialog.qml
    src/ui/qml/dialogs/FileEncryptionDialog.qml
    src/ui/qml/dialogs/WifiDiagnosisDialog.qml
    src/ui/qml/dialogs/WebhookNotificationDialog.qml
    src/ui/qml/dialogs/BcUserDialog.qml
    src/ui/qml/dialogs/ConfirmDialog.qml
    src/ui/qml/dialogs/ShortcutsDialog.qml
    src/ui/qml/dialogs/VideoExportDialog.qml
    src/ui/qml/dialogs/TimeLapseDialog.qml
    src/ui/qml/dialogs/TimeLapseGalleryDialog.qml
    src/ui/qml/dialogs/RecordCodeDialog.qml
    src/ui/qml/dialogs/NoticeDialog.qml
    src/ui/qml/dialogs/FishModeDialog.qml
    src/ui/qml/dialogs/SingleSelectDialog.qml
    src/ui/qml/dialogs/EventClipPlayer.qml
    src/ui/qml/dialogs/EventClipPlayerDialog.qml
    src/ui/qml/dialogs/AiSummaryDialog.qml
    src/ui/qml/dialogs/ExportDialog.qml
    src/ui/qml/dialogs/MotionTrackDialog.qml
    src/ui/qml/dialogs/SavedLayoutDialog.qml
    src/ui/qml/dialogs/DetectionZoneDialog.qml
    src/ui/qml/dialogs/TargetSizeDialog.qml
    src/ui/qml/dialogs/PtzFocusAreaDialog.qml
    src/ui/qml/dialogs/MotionSensitivityDialog.qml
    src/ui/qml/dialogs/PrivacyMaskDialog.qml
    src/ui/qml/dialogs/PolygonMaskDialog.qml
    src/ui/qml/dialogs/PolygonMask.js
    src/ui/qml/dialogs/AddCameraDialog.qml
    src/ui/qml/components/LensPicture.qml
    src/ui/qml/dialogs/TrackMaskDialog.qml
    src/ui/qml/dialogs/SmartAiRulesDialog.qml
    src/ui/qml/dialogs/FlowRulesDialog.qml
    src/ui/qml/dialogs/HeatmapChannelsDialog.qml
    src/ui/qml/dialogs/TriggerRecordDialog.qml
    src/ui/qml/dialogs/SceneAlarmTypeDialog.qml
    src/ui/qml/dialogs/PreRecordPlanDialog.qml
    src/ui/qml/dialogs/SmartBatteryModeDialog.qml
    src/ui/qml/dialogs/BatteryModeDialog.qml
    src/ui/qml/dialogs/PowerSwitchDialog.qml
    src/ui/qml/dialogs/PowerModeFpsDialog.qml
    src/ui/qml/dialogs/AutoReplyDialog.qml
    src/ui/qml/dialogs/FirmwareDialog.qml
    src/ui/qml/dialogs/UidDialog.qml
    src/ui/qml/dialogs/DeviceLogsDialog.qml
    src/ui/qml/dialogs/DataMigrateDialog.qml
    src/ui/qml/dialogs/AlarmScheduleDialog.qml
)
# Strip the src/ui/qml/ prefix so module paths are clean (Main.qml, pages/..., etc.)
foreach(qml_file IN LISTS APP_QML_FILES)
    string(REPLACE "src/ui/qml/" "" qml_alias "${qml_file}")
    set_source_files_properties(${qml_file} PROPERTIES QT_RESOURCE_ALIAS "${qml_alias}")
endforeach()
set_source_files_properties(src/ui/qml/Theme.qml PROPERTIES QT_QML_SINGLETON_TYPE TRUE)

qt_add_qml_module(reolink-client
    URI ReolinkApp
    VERSION 1.0
    QML_FILES ${APP_QML_FILES}
)

# Fisheye dewarp shader → compiled .qsb, exposed under the module's qml resource
# path so FisheyeView can reference it as qrc:/qt/qml/ReolinkApp/shaders/...
qt_add_shaders(reolink-client "reolink_shaders"
    PREFIX "/qt/qml/ReolinkApp"
    FILES src/ui/shaders/dewarp.frag
    OUTPUTS shaders/dewarp.frag.qsb
)

# App-icon PNGs, embedded so main.cpp can set the window/taskbar icon from
# :/icons/reolink-<size>.png without depending on an installed theme or the
# Qt SVG plugin. BASE strips the path so the alias is just the file name.
qt_add_resources(reolink-client "app_icons"
    PREFIX "/icons"
    BASE "packaging/icons"
    FILES
        packaging/icons/reolink-16.png
        packaging/icons/reolink-24.png
        packaging/icons/reolink-32.png
        packaging/icons/reolink-48.png
        packaging/icons/reolink-64.png
        packaging/icons/reolink-128.png
        packaging/icons/reolink-256.png
)
# Toolbar icons (Material Symbols Rounded, Apache-2.0; see src/ui/icons/README.md),
# white PNGs at 1x/2x/3x tinted at runtime: :/icons/ui/<name>.png.
file(GLOB UI_ICON_PNGS RELATIVE "${CMAKE_CURRENT_SOURCE_DIR}" "src/ui/icons/*.png")
qt_add_resources(reolink-client "ui_icons"
    PREFIX "/icons/ui"
    BASE "src/ui/icons"
    FILES ${UI_ICON_PNGS}
)

# Symbols the system's fonts may lack (see src/ui/fonts/README.md).
qt_add_resources(reolink-client "symbol_fonts"
    PREFIX "/fonts"
    BASE "src/ui/fonts"
    FILES src/ui/fonts/symbols2.ttf src/ui/fonts/symbols.ttf src/ui/fonts/math.ttf
          src/ui/fonts/blocks.ttf src/ui/fonts/emoji.ttf
)

target_link_libraries(reolink-client PRIVATE reolink_core Qt6::QuickControls2 Qt6::Widgets)

qt_add_translations(reolink-client
    TS_FILES i18n/reolink-client_en.ts i18n/reolink-client_es.ts i18n/reolink-client_de.ts i18n/reolink-client_ru.ts
    LUPDATE_OPTIONS -no-obsolete)

install(TARGETS reolink-client RUNTIME DESTINATION bin)
install(FILES packaging/io.github.todesengelx.ReolinkLinux.desktop
        DESTINATION share/applications)
install(FILES packaging/io.github.todesengelx.ReolinkLinux.metainfo.xml
        DESTINATION share/metainfo)
install(FILES packaging/io.github.todesengelx.ReolinkLinux.svg
        DESTINATION share/icons/hicolor/scalable/apps)
# Rasterized icon sizes for the hicolor theme (desktop menus, dock, tray) —
# installed under the theme's app-id name so the .desktop Icon= key resolves.
foreach(sz 16 24 32 48 64 128 256 512)
    install(FILES packaging/icons/reolink-${sz}.png
            DESTINATION share/icons/hicolor/${sz}x${sz}/apps
            RENAME io.github.todesengelx.ReolinkLinux.png)
endforeach()

# ---------------------------------------------------------------------------
# Tests
# ---------------------------------------------------------------------------
enable_testing()
foreach(t IN ITEMS test_jobs test_protocol test_features test_panorama test_panorama_protocol test_panorama_session test_database test_singleinstance test_tls test_baichuan test_rtsp_teardown test_logging test_saved_layouts test_event_filter test_playback_search_gate test_frame_slot test_stream_auth test_alarm_push test_bc_session test_fast_playback)
    qt_add_executable(${t} tests/${t}.cpp)
    target_link_libraries(${t} PRIVATE reolink_core Qt6::Test)
    add_test(NAME ${t} COMMAND ${t})
    set_tests_properties(${t} PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endforeach()
# The themed QML controls: no stock control left, AppDialog's keyboard rules.
qt_add_executable(test_qml_controls tests/test_qml_controls.cpp)
target_link_libraries(test_qml_controls PRIVATE Qt6::Quick Qt6::QuickControls2 Qt6::Test)
target_compile_definitions(test_qml_controls PRIVATE RL_QML_DIR="${CMAKE_CURRENT_SOURCE_DIR}/src/ui/qml")
add_test(NAME test_qml_controls COMMAND test_qml_controls)
set_tests_properties(test_qml_controls PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
# The Settings cards' column layout on wide windows (CardMasonry.qml).
qt_add_executable(test_card_masonry tests/test_card_masonry.cpp)
target_link_libraries(test_card_masonry PRIVATE Qt6::Quick Qt6::Test)
target_compile_definitions(test_card_masonry PRIVATE RL_QML_DIR="${CMAKE_CURRENT_SOURCE_DIR}/src/ui/qml")
add_test(NAME test_card_masonry COMMAND test_card_masonry)
set_tests_properties(test_card_masonry PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
# The live grid's shape per preset and window size (LiveGrid.js).
qt_add_executable(test_live_grid tests/test_live_grid.cpp)
target_link_libraries(test_live_grid PRIVATE Qt6::Qml Qt6::Test)
target_compile_definitions(test_live_grid PRIVATE RL_QML_DIR="${CMAKE_CURRENT_SOURCE_DIR}/src/ui/qml")
add_test(NAME test_live_grid COMMAND test_live_grid)
# Digital zoom on the video views: wheel and pinch zoom, pan limits (ZoomPan.js).
qt_add_executable(test_zoom_pan tests/test_zoom_pan.cpp)
target_link_libraries(test_zoom_pan PRIVATE Qt6::Qml Qt6::Test)
target_compile_definitions(test_zoom_pan PRIVATE RL_QML_DIR="${CMAKE_CURRENT_SOURCE_DIR}/src/ui/qml")
add_test(NAME test_zoom_pan COMMAND test_zoom_pan)
# When a live pane opens its native streams (LivePane.qml).
qt_add_executable(test_live_pane tests/test_live_pane.cpp src/ui/SoftwarePicture.cpp)
target_include_directories(test_live_pane PRIVATE src)
target_link_libraries(test_live_pane PRIVATE reolink_core Qt6::Quick Qt6::QuickControls2 Qt6::Test)
target_compile_definitions(test_live_pane PRIVATE RL_QML_DIR="${CMAKE_CURRENT_SOURCE_DIR}/src/ui/qml")
add_test(NAME test_live_pane COMMAND test_live_pane)
set_tests_properties(test_live_pane PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
# Which lenses of a dual-lens camera the playback page searches and plays.
qt_add_executable(test_playback_page tests/test_playback_page.cpp
    src/ui/SoftwarePicture.cpp src/ui/TimelineGeometry.cpp src/ui/TimelineTrack.cpp)
target_include_directories(test_playback_page PRIVATE src)
target_link_libraries(test_playback_page PRIVATE reolink_core Qt6::Quick Qt6::QuickControls2 Qt6::Test)
target_compile_definitions(test_playback_page PRIVATE RL_QML_DIR="${CMAKE_CURRENT_SOURCE_DIR}/src/ui/qml")
add_test(NAME test_playback_page COMMAND test_playback_page)
set_tests_properties(test_playback_page PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
# Video in a window without a graphics card: right way up, right place, colours.
qt_add_executable(test_software_picture tests/test_software_picture.cpp src/ui/SoftwarePicture.cpp)
target_include_directories(test_software_picture PRIVATE src)
target_link_libraries(test_software_picture PRIVATE reolink_core Qt6::Quick Qt6::Test)
add_test(NAME test_software_picture COMMAND test_software_picture)
set_tests_properties(test_software_picture PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software")
# The stream settings' choices: the web interface's range as the native table.
qt_add_executable(test_stream_table tests/test_stream_table.cpp)
target_link_libraries(test_stream_table PRIVATE Qt6::Qml Qt6::Test)
target_compile_definitions(test_stream_table PRIVATE RL_QML_DIR="${CMAKE_CURRENT_SOURCE_DIR}/src/ui/qml")
add_test(NAME test_stream_table COMMAND test_stream_table)
# The playback timeline's drawn layer: visible range, click hit-testing,
# bar merging, ticks, and the C++ item against the old QML logic.
qt_add_executable(test_timeline_track tests/test_timeline_track.cpp
    src/ui/TimelineGeometry.cpp src/ui/TimelineTrack.cpp)
target_include_directories(test_timeline_track PRIVATE src)
target_link_libraries(test_timeline_track PRIVATE Qt6::Quick Qt6::Test)
add_test(NAME test_timeline_track COMMAND test_timeline_track)
set_tests_properties(test_timeline_track PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
# Start-on-login desktop entry quoting, and the window toast's queue.
qt_add_executable(test_window_shell tests/test_window_shell.cpp
    src/ui/Autostart.cpp src/ui/ToastQueue.cpp)
target_include_directories(test_window_shell PRIVATE src)
target_link_libraries(test_window_shell PRIVATE Qt6::Core Qt6::Test)
add_test(NAME test_window_shell COMMAND test_window_shell)
# test_tls stands up a TLS server and drives a real FFmpeg open on a worker
# thread; it needs longer than the default and its own network permission.
set_tests_properties(test_tls PROPERTIES TIMEOUT 90)
