const translations = {
      en: {
        language: 'Language',
        wifiConfig: 'WiFi Config',
        nrlConfig: 'NRL Config',
        batteryConfig: 'Battery',
        serialGpsConfig: 'Serial / GPS Config',
        audioSettings: 'Audio Settings',
        firmwareUpdate: 'Firmware Update',
        homeTitle: 'Configuration',
        homeIntro: 'Choose the settings page to open.',
        backHome: 'Back to home',
        fmoConfig: 'FMO Config',
        configAp: 'Config AP',
        stationIp: 'Station IP',
        bootNotice: 'Hold BOOT for 5 seconds after startup to reset WiFi settings.',
        firmwareVersion: 'Firmware version',
        wifiHeadline: 'WiFi Config',
        wifiIntro: 'Set the WiFi network the device should join.',
        nrlHeadline: 'NRL Config',
        nrlIntro: 'Set server address and radio identity.',
        batteryHeadline: 'Battery',
        batteryIntro: 'Calibrate the on-board battery sense against a multimeter.',
        serialGpsHeadline: 'Serial / GPS Config',
        serialGpsIntro: 'Set UART parameters and GPS module power; live GPS status is shown below.',
        audioHeadline: 'Audio Settings',
        audioIntro: 'Set ES8311 output, volume, DRC, and EQ.',
        wifiAppliedHeadline: 'WiFi Saved',
        wifiAppliedIntro: 'WiFi settings were saved.',
        wifiErrorHeadline: 'WiFi Save Failed',
        wifiErrorIntro: 'Check the WiFi name and password.',
        nrlAppliedHeadline: 'NRL Saved',
        nrlAppliedIntro: 'NRL, server, and audio settings were saved.',
        nrlErrorHeadline: 'NRL Save Failed',
        nrlErrorIntro: 'Check server address, port, channel, callsign, SSID, and audio values.',
        network: 'Network',
        scanIdle: 'Click Scan to find nearby WiFi networks.',
        wifiSsid: 'WiFi SSID',
        wifiPassword: 'WiFi Password',
        wifiAddOrUpdate: 'Save & Connect',
        saveIpConfig: 'Save IP Settings',
        wifiSavedNetworks: 'Saved WiFi Networks',
        wifiSavedHint: 'Up to 5 networks; the displayed order is the connection priority.',
        wifiDelete: 'Delete',
        wifiPriorityUp: 'Up',
        wifiPriorityDown: 'Down',
        wifiNoSaved: 'No saved WiFi networks.',
        cellular4gTitle: '4G Cellular (ML307R)',
        cellular4gHint: 'Onboard 4G AT-Socket link; works standalone or as WiFi failover.',
        cellular4gEnable: 'Enable 4G Modem',
        cellular4gPreferWifi: 'Prefer WiFi when both online',
        cellular4gKeepAp: 'Keep Config AP active when online via 4G only',
        cellular4gApn: 'APN (leave empty for carrier auto)',
        cellular4gSave: 'Save 4G Settings',
        cellular4gReconnect: 'Redial 4G',
        dhcp: 'DHCP',
        useDhcp: 'Use DHCP for station IP',
        wifiIp: 'WiFi IP',
        wifiMask: 'WiFi Mask',
        wifiGateway: 'WiFi Gateway',
        wifiDns: 'WiFi DNS',
        nearbyWifi: 'Nearby WiFi',
        selectWifi: 'Select detected WiFi...',
        scan: 'Scan',
        server: 'Server',
        serverHost: 'Server Host / IP',
        serverHostHint: 'Pick from the list or type a custom hostname / IP address',
        serverPort: 'Server Port',
        currentNrlServer: 'Current NRL server',
        serverListLoading: 'Loading server list...',
        serverListLoaded: 'Loaded {count} servers',
        serverListCached: 'Loaded {count} cached servers from flash',
        serverListFailed: 'Could not load the server list; the current server is retained.',
        saveWifi: 'Save WiFi Config',
        radio: 'Radio',
        channel: 'Channel (0-7)',
        callsign: 'Callsign',
        callsignHint: '4-6 letters/digits with at least one digit; optional -N SSID suffix. Lowercase is auto-uppercased. Invalid values are rejected, not truncated.',
        callsignSsid: 'SSID',
        pttTimeout: 'PTT Timeout (seconds, 5-3600)',
        voicePayloadBytes: 'Voice Packet Size (bytes, 160-500)',
        tailSuppressMs: 'Tail Suppression (ms, 0-5000, 0=off)',
        hpDrive: 'ES8311 HP Drive',
        hpDriveText: 'Enable headphone output drive (REG13 HPSW)',
        audio: 'Audio',
        micVolume: 'Mic Volume (0-255)',
        micVolumeEs8311: 'Mic Volume REG17 (0-255, -95.5..+32dB, 191=0dB)',
        micPcmGain: 'Mic PCM Gain (0.1-5.0x)',
        lineOutVolume: 'Line Out Volume (0-255)',
        lineOutVolumeEs8311: 'Line Out Volume REG32 (0-255, -95.5..+32dB, 191=0dB)',
        volume: 'Volume',
        audioProcessing: 'Audio Processing',
        adc: 'ADC',
        dac: 'DAC',
        aec: 'AEC / AI',
        micHpfFilter: 'Mic Mute Filter',
        micHpfFilterText: 'Mic input PCM software high-pass filter (~200Hz)',
        speakerHpfFilter: 'Speaker Mute Filter',
        speakerHpfFilterText: 'Speaker output PCM software high-pass filter (~200Hz)',
        drc: 'DRC',
        eq: 'EQ',
        input: 'Input',
        aecLabel: 'Acoustic Echo Cancellation',
        aecText: 'Enable esp-sr echo cancellation on mic uplink',
        aecReferenceSource: 'AEC Reference Source',
        aecRefNetwork: 'Network playback',
        aecRefMic: 'Second microphone',
        aiNoiseLabel: 'AI Noise Reduction',
        aiNoiseText: 'Enable esp-sr NSNET2 noise suppression on mic uplink',
        dmic: 'DMIC',
        dmicText: 'REG14 bit6 select DMIC from MIC1P',
        micInput: 'MIC1P-MIC1N Input',
        micInputText: 'REG14 bit4 line input select',
        adcPgaGain: 'ADC PGA Gain REG14 (0-10, 0..+30dB)',
        adcRampRate: 'ADC VC Ramp Rate REG15 (0-15, 0=off)',
        adcGainScale: 'ADC Gain Scale ADC_SCALE REG16 (0-7, 0..+42dB, rec 4=+24dB)',
        dmicLatchSense: 'DMIC Latch Sense',
        dmicLatchSenseText: 'REG15 bit0 latch on negative edge',
        adcSync: 'ADC Sync',
        adcSyncText: 'REG16 bit5 standard audio clock',
        adcInvert: 'ADC Invert',
        adcInvertText: 'REG16 bit4 ADC polarity inverted',
        adcRamClear: 'ADC RAM Clear',
        adcRamClearText: 'REG16 bit3 clear ADC RAM',
        alcAutomute: 'ALC / Automute',
        alcEnable: 'ALC Enable',
        alcEnableText: 'REG18 bit7 auto level control',
        adcAutomuteEnable: 'ADC Automute Enable',
        adcAutomuteEnableText: 'REG18 bit6 automute',
        alcWindowSize: 'ALC Window Size REG18 (0-15)',
        alcMaxLevel: 'ALC Max Level REG19 (0-15, -30.1..-6.0dBFS)',
        alcMinLevel: 'ALC Min Level REG19 (0-15, -30.1..-6.0dBFS)',
        adcAutomuteWindow: 'ADC Automute Window REG1A (0-15)',
        adcAutomuteNoiseGate: 'ADC Automute Noise Gate REG1A (0-15, -96..-30dB)',
        adcAutomuteVolume: 'ADC Automute Volume REG1B (0-7, 0..-28dB)',
        hpfEq: 'HPF / EQ',
        adcHpfStage1: 'ADC HPF Stage 1 REG1B (0-31)',
        adcHpfStage2: 'ADC HPF Stage 2 REG1C (0-31)',
        adcEqBypass: 'ADC EQ Bypass',
        adcEqBypassText: 'REG1C bit6 bypass ADC EQ',
        adcDynamicHpf: 'ADC Dynamic HPF',
        adcDynamicHpfText: 'REG1C bit5 dynamic HPF',
        adcEqCoefficients: 'ADC EQ Coefficients',
        adcEqCoefficientsText: '30-bit unsigned register values for B0/A1/A2/B1/B2',
        adceqB0: 'ADCEQ B0 (REG1D-20)',
        adceqA1: 'ADCEQ A1 (REG21-24)',
        adceqA2: 'ADCEQ A2 (REG25-28)',
        adceqB1: 'ADCEQ B1 (REG29-2C)',
        adceqB2: 'ADCEQ B2 (REG2D-30)',
        output: 'Output',
        drcEnable: 'ES8311 DRC Enable',
        drcEnableText: 'Enable DAC DRC (REG34 bit7)',
        drcWindowSize: 'DRC Window Size REG34 (0-15)',
        drcMaxLevel: 'DRC Max Level REG35 (0-15, -30.1..-6.0dBFS)',
        drcMinLevel: 'DRC Min Level REG35 (0-15, -30.1..-6.0dBFS)',
        dacRampRate: 'DAC Ramp Rate REG37 (0-15, 0=off)',
        dacEqBypass: 'DAC EQ Bypass',
        dacEqBypassText: 'Bypass DAC EQ (REG37 bit3)',
        dacEqCoefficients: 'DAC EQ Coefficients',
        dacEqCoefficientsText: '30-bit unsigned register values for B0/B1/A1',
        daceqB0: 'DACEQ B0 (REG38-3B)',
        daceqB1: 'DACEQ B1 (REG3C-3F)',
        daceqA1: 'DACEQ A1 (REG40-43)',
        saveNrl: 'Save NRL Config',
        scanning: 'Scanning...',
        foundPrefix: 'Found ',
        foundSuffix: ' WiFi networks',
        noneFound: 'No WiFi networks found',
        scanFailed: 'Scan failed',
        saveItem: 'Save',
        audioResetDefaults: 'Restore Defaults',
        audioExpertMode: 'Expert Mode',
        saved: 'Saved',
        saveFailed: 'Save failed',
        sent: 'Sent',
        sendFailed: 'Send failed',
        mediaConfig: 'Media / Nanny',
        aprsConfig: 'APRS',
        signalingConfig: 'Signaling / CTCSS',
        serialPorts: 'Serial Ports',
        uart0Reserved: 'UART0 is reserved for system logs and serial AT commands.',
        uart1Sci: 'UART1 - SCI transparent serial',
        uart2Gps: 'UART2 - GPS NMEA',
        serialEnabled: 'Enable this serial port',
        serialRxPin: 'RX GPIO',
        serialTxPin: 'TX GPIO',
        serialBaud: 'Baud rate',
        serialDataBits: 'Data bits',
        serialParity: 'Parity (N/E/O)',
        serialStopBits: 'Stop bits',
        signalingHeadline: 'CW / MDC1200 / DTMF / CTCSS',
        signalingIntro: 'Configure CW and signaling decode sources and voice-tail transmit destinations.',
        ctcssRoutes: 'CTCSS / PL Receive',
        mdcRoutes: 'MDC1200 Routes',
        cwRoutes: 'CW / Morse Decode',
        cwDecodeMicText: 'Decode Morse audio received from microphone/radio',
        cwDecodeNrlText: 'Decode Morse audio in NRL downlink voice',
        dtmfRoutes: 'DTMF Routes',
        decodeMic: 'Decode from MIC',
        decodeNrl: 'Decode from NRL',
        ctcssDecodeMicText: 'Detect the standard CTCSS frequency from microphone/radio audio',
        ctcssDecodeNrlText: 'Detect the standard CTCSS frequency from NRL downlink audio',
        encodeNrl: 'Send to NRL',
        encodeSpeaker: 'Send to speaker',
        mdcDecodeMicText: 'Decode MDC1200 received from microphone/radio',
        mdcDecodeNrlText: 'Decode MDC1200 in network downlink audio',
        mdcEncodeNrlText: 'Append MDC1200 after local PTT release',
        mdcEncodeSpeakerText: 'Append MDC1200 after NRL voice ends',
        dtmfDecodeMicText: 'Decode DTMF received from microphone/radio',
        dtmfDecodeNrlText: 'Decode DTMF in network downlink audio',
        dtmfEncodeNrlText: 'Append DTMF after local PTT release',
        dtmfEncodeSpeakerText: 'Append DTMF after NRL voice ends',
        mdcOpcode: 'Opcode (hex)',
        mdcArgument: 'Argument (hex)',
        mdcUnitId: 'MDC ID (4 hex digits)',
        dtmfId: 'DTMF ID',
        aprsHeadline: 'APRS',
        aprsIntro: 'GPS beacons to APRS-IS and AFSK over the radio; stations heard are listed below.',
        aprsSwitches: 'APRS',
        aprsEnabled: 'APRS',
        aprsEnabledText: 'Master switch for the APRS transceiver',
        aprsNet: 'APRS-IS Network',
        aprsNetText: 'Send beacons to and hear stations from the APRS-IS server',
        aprsRfTx: 'RF Transmit (AFSK)',
        aprsRfTxText: 'Modulate beacons out through the speaker into the radio',
        aprsRfRx: 'RF Receive (AFSK)',
        aprsRfRxText: 'Demodulate APRS audio heard on the microphone/radio',
        aprsAuto: 'Auto interval',
        aprsAutoText: 'With a GPS fix, beacon faster while moving (30 s at 60+ km/h, after a 300 m jump, or 10 s after a significant turn); the interval below is the ceiling when parked',
        aprsFixed: 'Fixed beacon without GPS',
        aprsFixedText: 'When GPS has no fix, allow periodic beacons using the configured default position',
        gpsPower: 'GPS Power',
        gpsPowerText: 'Powers the GPS module; when off, APRS has no fix and uses the default position per the fixed-beacon rule',
        aprsNrlTx: 'NRL Network Transmit (AFSK)',
        aprsNrlTxText: 'Modulate beacons/messages out through the NRL network voice uplink',
        aprsNrlRx: 'NRL Network Receive (AFSK)',
        aprsNrlRxText: 'Demodulate APRS audio arriving over the NRL network voice downlink',
                aprsFwdRfIs: 'Gateway RF \u2192 APRS-IS',
                aprsFwdRfIsText: 'iGate upload: relay packets heard on the microphone/radio to APRS-IS',
                aprsFwdIsRf: 'Gateway APRS-IS \u2192 RF',
                aprsFwdIsRfText: 'Relay packets from APRS-IS out as AFSK through the radio (needs RF Transmit)',
                aprsFwdNrlIs: 'Gateway NRL \u2192 APRS-IS',
                aprsFwdNrlIsText: 'Relay packets heard on the NRL network downlink to APRS-IS',
                aprsFwdIsNrl: 'Gateway APRS-IS \u2192 NRL',
                aprsFwdIsNrlText: 'Relay packets from APRS-IS out as AFSK through the NRL network (needs NRL Transmit)',
                aprsFwdRfNrl: 'Gateway RF \u2192 NRL',
                aprsFwdRfNrlText: 'Relay packets heard on the microphone/radio out through the NRL network (needs NRL Transmit)',
                aprsFwdNrlRf: 'Gateway NRL \u2192 RF',
                aprsFwdNrlRfText: 'Relay packets heard on the NRL network out as AFSK through the radio (needs RF Transmit)',
        aprsMessage: 'Manual APRS Message',
        aprsMessageHint: 'Sent over APRS-IS when linked, and as AFSK on every enabled audio path.',
        aprsMsgDest: 'Addressee callsign (A-Z 0-9 -, e.g. BI4UMD-9)',
        aprsMsgText: 'Message text (up to 67 bytes)',
        aprsMsgSend: 'Send (switches)',
        aprsMsgRf: 'TX to RF / Speaker',
        aprsMsgNrl: 'TX to NRL Network',
        aprsMsgIs: 'Send to APRS-IS',
        aprsMsgSent: 'Sent',
        gpsLive: 'GPS Live Information',
        gpsFixStatus: 'Fix status',
        gpsSatellites: 'Satellites',
        gpsSatellitesUsed: 'Satellites used (GGA)',
        gpsSatellitesVisible: 'Satellites visible (GSV)',
        gpsGsvUpdated: 'GSV updated',
        gpsSatelliteSignals: 'Satellite signals (constellation/PRN, elevation, azimuth, SNR)',
        gpsNoSatelliteSignals: 'No GSV satellite signal data',
        gpsLatitude: 'Latitude',
        gpsLongitude: 'Longitude',
        gpsSpeed: 'Speed',
        gpsCourse: 'Course',
        gpsAltitude: 'Altitude',
        gpsAccuracy: 'Fix quality / HDOP',
        gpsUpdated: 'NMEA updated',
        gpsFixed: 'Fixed',
        gpsAcquiring: 'Acquiring',
        aprsSettings: 'APRS Settings',
        aprsSettingsHint: 'Independent APRS callsign (leave blank to fallback to NRL callsign); passcode is derived automatically.',
        aprsCallsign: 'APRS Callsign',
        aprsServer: 'APRS-IS Server',
        aprsPort: 'Port',
        aprsSsid: 'SSID (0-15)',
        aprsSymbol: 'Symbol (table+code)',
        aprsInterval: 'Beacon interval (s, 10-3600)',
        aprsPath: 'RF path',
        aprsLat: 'Default latitude (WGS-84 ddmm.mmmm or decimal degrees; N added automatically)',
        aprsLon: 'Default longitude (WGS-84 dddmm.mmmm or decimal degrees; E added automatically)',
        aprsComment: 'Beacon comment (up to 219 UTF-8 bytes)',
        aprsBeaconNow: 'Beacon (switches)',
        aprsBeaconRf: 'TX to RF / Speaker',
        aprsBeaconNrl: 'TX to NRL Network',
        aprsBeaconIs: 'Send to APRS-IS',
        aprsStations: 'Stations Heard',
        aprsStnCall: 'Callsign',
        aprsStnPos: 'Lat / Lon',
        aprsStnAlt: 'Alt',
        aprsStnDist: 'Distance',
        aprsStnSpeed: 'Speed',
        aprsStnCourse: 'Course',
        aprsStnAge: 'Heard',
        aprsStnComment: 'Comment',
        aprsStnEmpty: 'No stations heard yet.',
        mediaHeadline: 'Media / Nanny',
        mediaIntro: 'Configure playback target, nanny beacon, net radio, and SMB network share.',
        playback: 'Playback',
        musicTarget: 'Playback Target',
        musicTargetHint: 'One shared setting for everything the player outputs: music, nanny beacon, and net radio.',
        targetLocal: 'Local speaker',
        targetNet: 'NRL network',
        targetBoth: 'Local + network',
        espnowLabel: 'ESP-NOW Intercom',
        espnowText: 'Off-grid voice link between nearby devices',
        espnowRxLabel: 'ESP-NOW Receive',
        espnowRxText: 'Hear intercom voice even while TX stays off',
        espnowCodec: 'ESP-NOW Voice Codec (TX)',
        nannyBeacon: 'Nanny Beacon',
        nannyBeaconHint: 'Play a beacon file every N minutes through the configured target.',
        beaconPath: 'Beacon file path',
        beaconInterval: 'Interval (minutes, 1-1440)',
        beaconEnabledText: 'Beacon armed (uncheck and Save to disable)',
        netRadio: 'Net Radio',
        radioUrl: 'Stream URL (http:// or https://)',
        radioPlay: 'Play',
        radioStop: 'Stop',
        radioFavs: 'Favorite stations',
        radioFavName: 'Station name',
        radioFavUrl: 'Stream URL (http:// or https://)',
        radioFavAdd: 'Add favorite',
        radioFavDelete: 'Delete',
        radioFavEmpty: 'No favorites yet. Add a station below.',
        smbShare: 'Network Share (SMB)',
        smbServer: 'Server (NAS / PC)',
        smbShareName: 'Share name',
        smbUser: 'Username (empty = guest)',
        smbPassword: 'Password',
        smbClear: 'Clear',
        musicLibrary: 'Music Playback',
        musicPrev: 'Previous',
        musicStop: 'Stop',
        musicNext: 'Next',
        musicRepeatList: 'Repeat list',
        musicRepeatOne: 'Repeat one',
        musicUp: 'Up',
        musicRefresh: 'Rescan',
        musicLoading: 'Loading...',
        musicPagePrev: 'Previous page',
        musicPageNext: 'Next page',
        musicSourcesHint: 'Mounted SMB, TF/SD and USB sources appear here automatically. Tap a folder to browse and a track to play.',
        musicNoSources: 'No storage source is mounted.',
        musicNoEntries: 'No supported tracks or subfolders in this directory.',
        musicScanning: 'Scanning directory... Large SMB folders may take a while.',
        musicScanFailed: 'Directory scan timed out or failed. Tap Rescan to retry.',
        musicStopped: 'Stopped',
        musicActionFailed: 'Playback action failed',
        musicFavoriteNeedsSd: 'Favorites require a mounted TF/SD card',
        musicOutput: 'Music Output Device',
        outputSpk: 'Onboard speaker',
        outputBt: 'Bluetooth headset (A2DP)',
        voiceCodec: 'NRL Voice Codec (TX)',
        codecG711: 'G.711 8 kHz (compatible)',
        codecOpus: 'Opus 16 kHz wideband',
        voiceLink: 'Voice Link',
        pttMode: 'PTT Mode',
        pttModeNrl: 'NRL network PTT',
        pttModeEspnow: 'ESP-NOW PTT',
        pttModeFmo: 'FMO PTT',
        aiAssistant: 'AI Assistant (xiaozhi)',
        aiUrl: 'Server URL (ws:// or wss://)',
        aiToken: 'Access Token',
        aiEnabledText: 'Enable the assistant connection'
      },
      zh: {
        language: '语言',
        wifiConfig: 'WiFi配置',
        nrlConfig: 'NRL配置',
        batteryConfig: '电池',
        serialGpsConfig: '串口 / GPS 配置',
        audioSettings: '音频设置',
        firmwareUpdate: '固件升级',
        homeTitle: '配置导航',
        homeIntro: '选择要打开的管理页面。',
        backHome: '返回导航首页',
        fmoConfig: 'FMO配置',
        configAp: '配置热点',
        stationIp: '联网地址',
        bootNotice: '开机后按住 BOOT 5 秒可重置 WiFi 和服务器设置。',
        firmwareVersion: '固件版本',
        wifiHeadline: 'WiFi配置',
        wifiIntro: '设置设备要连接的 WiFi 网络。',
        nrlHeadline: 'NRL配置',
        nrlIntro: '设置服务器地址和电台身份。',
        batteryHeadline: '电池',
        batteryIntro: '使用万用表校准板载电池电压采样。',
        serialGpsHeadline: '串口 / GPS 配置',
        serialGpsIntro: '设置串口参数和 GPS 电源，下方显示 GPS 实时状态。',
        audioHeadline: '音频设置',
        audioIntro: '设置 ES8311 输出、音量、DRC 和 EQ。',
        wifiAppliedHeadline: 'WiFi已保存',
        wifiAppliedIntro: 'WiFi 设置已保存。',
        wifiErrorHeadline: 'WiFi保存失败',
        wifiErrorIntro: '请检查 WiFi 名称和密码。',
        nrlAppliedHeadline: 'NRL已保存',
        nrlAppliedIntro: 'NRL、服务器和音频设置已保存。',
        nrlErrorHeadline: 'NRL保存失败',
        nrlErrorIntro: '请检查服务器地址、端口、信道、呼号、SSID 和音频数值。',
        network: '网络',
        scanIdle: '点击扫描查找附近 WiFi。',
        wifiSsid: 'WiFi名称',
        wifiPassword: 'WiFi密码',
        wifiAddOrUpdate: '保存并连接',
        saveIpConfig: '保存 IP 设置',
        wifiSavedNetworks: '已保存的 WiFi 热点',
        wifiSavedHint: '最多保存 5 个热点，显示顺序就是连接优先级。',
        wifiDelete: '删除',
        wifiPriorityUp: '上移',
        wifiPriorityDown: '下移',
        wifiNoSaved: '尚未保存 WiFi 热点。',
        cellular4gTitle: '4G 蜂窝网络 (ML307R)',
        cellular4gHint: '板载 4G 移动网络（AT-Socket），支持纯 4G 或 WiFi 断网自动切换。',
        cellular4gEnable: '启用 4G 模组',
        cellular4gPreferWifi: 'WiFi 与 4G 同时在线时优先走 WiFi',
        cellular4gKeepAp: '仅 4G 在线时保留配置热点（方便手机访问 Web）',
        cellular4gApn: 'APN（留空使用运营商自动配置）',
        cellular4gSave: '保存 4G 设置',
        cellular4gReconnect: '重新拨号',
        dhcp: 'DHCP',
        useDhcp: '联网地址使用 DHCP 自动获取',
        wifiIp: 'WiFi IP 地址',
        wifiMask: 'WiFi 子网掩码',
        wifiGateway: 'WiFi 网关',
        wifiDns: 'WiFi DNS',
        nearbyWifi: '附近WiFi',
        selectWifi: '选择扫描到的 WiFi...',
        scan: '扫描',
        server: '服务器',
        serverHost: '服务器地址 / IP',
        serverHostHint: '可从列表选择，也可直接输入自定义主机名 / IP 地址',
        serverPort: '服务器端口',
        currentNrlServer: '当前 NRL 服务器',
        serverListLoading: '正在加载服务器列表...',
        serverListLoaded: '已加载 {count} 个服务器',
        serverListCached: '已从 Flash 加载 {count} 个缓存服务器',
        serverListFailed: '服务器列表加载失败，已保留当前服务器。',
        saveWifi: '保存WiFi配置',
        radio: '电台',
        channel: '信道 (0-7)',
        callsign: '呼号',
        callsignHint: '4-6 位字母/数字且至少含一位数字；可带 -N 数字 SSID 后缀；小写自动转大写。非法呼号会被拒绝而不是截断。',
        callsignSsid: 'SSID',
        pttTimeout: 'PTT 超时 (秒, 5-3600)',
        voicePayloadBytes: '语音包大小 (字节, 160-500)',
        tailSuppressMs: '尾音消除 (毫秒, 0-5000, 0=关闭)',
        hpDrive: 'ES8311耳机驱动',
        hpDriveText: '启用耳机输出驱动 (REG13 HPSW)',
        audio: '音频',
        micVolume: '麦克风音量 (0-255)',
        micVolumeEs8311: '麦克风音量 REG17 (0-255, -95.5~+32dB, 191=0dB)',
        micPcmGain: '麦克风 PCM 增益 (0.1-5.0 倍)',
        lineOutVolume: '线路输出音量 (0-255)',
        lineOutVolumeEs8311: '线路输出音量 REG32 (0-255, -95.5~+32dB, 191=0dB)',
        volume: '音量',
        audioProcessing: '音频处理',
        adc: 'ADC 输入',
        dac: 'DAC 输出',
        aec: 'AEC / AI 降噪',
        micHpfFilter: '麦克风哑音过滤',
        micHpfFilterText: '麦克风输入 PCM 软件高通滤波 (~200Hz)',
        speakerHpfFilter: '扬声器哑音过滤',
        speakerHpfFilterText: '扬声器输出 PCM 软件高通滤波 (~200Hz)',
        drc: 'DRC 动态范围控制',
        eq: 'EQ 均衡',
        input: '输入',
        aecLabel: '声学回声消除',
        aecText: '启用 esp-sr 麦克风上行回声消除',
        aecReferenceSource: 'AEC 参照来源',
        aecRefNetwork: '网络下行语音',
        aecRefMic: '第二路麦克风',
        aiNoiseLabel: 'AI降噪',
        aiNoiseText: '启用 esp-sr NSNET2 麦克风上行降噪',
        dmic: '数字麦克风',
        dmicText: 'REG14 bit6 从 MIC1P 选择 DMIC',
        micInput: 'MIC1P-MIC1N 输入',
        micInputText: 'REG14 bit4 选择线路输入',
        adcPgaGain: 'ADC 模拟增益 PGA REG14 (0-10, 0~+30dB)',
        adcRampRate: 'ADC 音量爬升速率 REG15 (0-15, 0=关闭)',
        adcGainScale: 'ADC 增益缩放 ADC_SCALE REG16 (0-7, 0~+42dB, 推荐4=+24dB)',
        dmicLatchSense: 'DMIC 锁存边沿',
        dmicLatchSenseText: 'REG15 bit0 负边沿锁存',
        adcSync: 'ADC 同步',
        adcSyncText: 'REG16 bit5 标准音频时钟',
        adcInvert: 'ADC 反相',
        adcInvertText: 'REG16 bit4 ADC 极性反相',
        adcRamClear: '清除 ADC RAM',
        adcRamClearText: 'REG16 bit3 清除 ADC RAM',
        alcAutomute: 'ALC / 自动静音',
        alcEnable: '启用 ALC',
        alcEnableText: 'REG18 bit7 自动电平控制',
        adcAutomuteEnable: '启用 ADC 自动静音',
        adcAutomuteEnableText: 'REG18 bit6 自动静音',
        alcWindowSize: 'ALC 窗口大小 REG18 (0-15)',
        alcMaxLevel: 'ALC 目标上限 REG19 (0-15, -30.1~-6.0dBFS)',
        alcMinLevel: 'ALC 目标下限 REG19 (0-15, -30.1~-6.0dBFS)',
        adcAutomuteWindow: 'ADC 自动静音窗口 REG1A (0-15)',
        adcAutomuteNoiseGate: 'ADC 自动静音门限 REG1A (0-15, -96~-30dB)',
        adcAutomuteVolume: 'ADC 自动静音衰减 REG1B (0-7, 0~-28dB)',
        hpfEq: '高通滤波 / EQ',
        adcHpfStage1: 'ADC 高通滤波 1 级 REG1B (0-31)',
        adcHpfStage2: 'ADC 高通滤波 2 级 REG1C (0-31)',
        adcEqBypass: '旁路 ADC EQ',
        adcEqBypassText: 'REG1C bit6 旁路 ADC EQ',
        adcDynamicHpf: 'ADC 动态高通滤波',
        adcDynamicHpfText: 'REG1C bit5 动态高通滤波',
        adcEqCoefficients: 'ADC EQ 系数',
        adcEqCoefficientsText: 'B0/A1/A2/B1/B2 的 30 位无符号寄存器值',
        adceqB0: 'ADCEQ B0 (REG1D-20)',
        adceqA1: 'ADCEQ A1 (REG21-24)',
        adceqA2: 'ADCEQ A2 (REG25-28)',
        adceqB1: 'ADCEQ B1 (REG29-2C)',
        adceqB2: 'ADCEQ B2 (REG2D-30)',
        output: '输出',
        drcEnable: '启用 ES8311 DRC',
        drcEnableText: '启用 DAC DRC (REG34 bit7)',
        drcWindowSize: 'DRC 窗口大小 REG34 (0-15)',
        drcMaxLevel: 'DRC 目标上限 REG35 (0-15, -30.1~-6.0dBFS)',
        drcMinLevel: 'DRC 目标下限 REG35 (0-15, -30.1~-6.0dBFS)',
        dacRampRate: 'DAC 爬升速率 REG37 (0-15, 0=关闭)',
        dacEqBypass: '旁路 DAC EQ',
        dacEqBypassText: '旁路 DAC EQ (REG37 bit3)',
        dacEqCoefficients: 'DAC EQ 系数',
        dacEqCoefficientsText: 'B0/B1/A1 的 30 位无符号寄存器值',
        daceqB0: 'DACEQ B0 (REG38-3B)',
        daceqB1: 'DACEQ B1 (REG3C-3F)',
        daceqA1: 'DACEQ A1 (REG40-43)',
        saveNrl: '保存NRL配置',
        scanning: '正在扫描...',
        foundPrefix: '找到 ',
        foundSuffix: ' 个 WiFi 网络',
        noneFound: '没有找到 WiFi 网络',
        scanFailed: '扫描失败',
        saveItem: '保存',
        saved: '已保存',
        saveFailed: '保存失败',
        sent: '已发送',
        sendFailed: '发送失败',
        battery: '电池',
        batteryHint: '使用万用表校准板载电池电压采样。',
        batteryRaw: '原始读数 (mV)',
        batteryCalibrated: '校准后 (mV)',
        batteryActual: '万用表测量值 (mV) -- 点击校准按当前读数拟合系数',
        batteryCalibrate: '校准',
        batteryScale: '校准系数 (500-2000，1000 表示不修正)',
        mediaConfig: '媒体/保姆',
        aprsConfig: 'APRS',
        signalingConfig: '信令 / CTCSS',
        serialPorts: '串口配置',
        uart0Reserved: 'UART0 固定保留给系统日志和串口 AT 指令。',
        uart1Sci: 'UART1 - SCI 透明串口',
        uart2Gps: 'UART2 - GPS NMEA',
        serialEnabled: '启用此串口',
        serialRxPin: 'RX GPIO',
        serialTxPin: 'TX GPIO',
        serialBaud: '波特率',
        serialDataBits: '数据位',
        serialParity: '校验位 (N/E/O)',
        serialStopBits: '停止位',
        signalingHeadline: 'CW / MDC1200 / DTMF / CTCSS 信令',
        signalingIntro: '配置 CW 与其他信令的 MIC、NRL 音频解码来源，以及语音结束后的信令发送目标。',
        ctcssRoutes: 'CTCSS / 模拟亚音接收',
        mdcRoutes: 'MDC1200 收发',
        cwRoutes: 'CW / 莫尔斯解码',
        cwDecodeMicText: '解码麦克风或电台收到的 CW 莫尔斯语音',
        cwDecodeNrlText: '解码 NRL 网络下行语音中的 CW 莫尔斯信号',
        dtmfRoutes: 'DTMF 收发',
        decodeMic: '从 MIC 解码',
        decodeNrl: '从 NRL 解码',
        ctcssDecodeMicText: '识别麦克风或电台音频中的标准 CTCSS 亚音频率',
        ctcssDecodeNrlText: '识别 NRL 网络下行音频中的标准 CTCSS 亚音频率',
        encodeNrl: '发送到 NRL',
        encodeSpeaker: '发送到喇叭',
        mdcDecodeMicText: '解码麦克风或电台收到的 MDC1200',
        mdcDecodeNrlText: '解码 NRL 网络下行音频中的 MDC1200',
        mdcEncodeNrlText: '本地 PTT 松开后追加 MDC1200',
        mdcEncodeSpeakerText: 'NRL 网络语音结束后向喇叭追加 MDC1200',
        dtmfDecodeMicText: '解码麦克风或电台收到的 DTMF',
        dtmfDecodeNrlText: '解码 NRL 网络下行音频中的 DTMF',
        dtmfEncodeNrlText: '本地 PTT 松开后追加 DTMF',
        dtmfEncodeSpeakerText: 'NRL 网络语音结束后向喇叭追加 DTMF',
        mdcOpcode: '操作码（十六进制）',
        mdcArgument: '参数（十六进制）',
        mdcUnitId: 'MDC ID（4位十六进制）',
        dtmfId: 'DTMF ID',
        aprsHeadline: 'APRS 收发',
        aprsIntro: 'GPS 位置上报到 APRS-IS 服务器，或经电台 AFSK 收发；下方列出收到的台站。',
        aprsSwitches: 'APRS',
        aprsEnabled: 'APRS 总开关',
        aprsEnabledText: 'APRS 收发功能总开关',
        aprsNet: 'APRS-IS 网络',
        aprsNetText: '向 APRS-IS 服务器上报位置并接收周边台站',
        aprsRfTx: '射频发射 (AFSK)',
        aprsRfTxText: '信标经扬声器调制后由电台发射',
        aprsRfRx: '射频接收 (AFSK)',
        aprsRfRxText: '解调麦克风/电台收到的 APRS 音频',
        aprsAuto: '自动发送间隔',
        aprsAutoText: 'GPS 定位有效时按移动状态自动加快信标（60 km/h 以上 30 秒一次、位移超 300 米或明显转弯后最快 10 秒补发）；静止时使用下方设定的间隔',
        aprsFixed: '无 GPS 固定信标',
        aprsFixedText: 'GPS 没有定位时，允许使用下方默认坐标周期发送信标',
        gpsPower: 'GPS 电源',
        gpsPowerText: '关闭后 GPS 模块断电，APRS 无定位时按规则使用默认位置',
        aprsNrlTx: 'NRL 网络发送 (AFSK)',
        aprsNrlTxText: '将信标/消息调制成 AFSK 音频，经 NRL 网络语音上行发送',
        aprsNrlRx: 'NRL 网络接收 (AFSK)',
        aprsNrlRxText: '解调从 NRL 网络语音下行收到的 APRS 音频',
                aprsFwdRfIs: '网关 RF \u2192 APRS-IS',
                aprsFwdRfIsText: 'iGate 上行：把麦克风/电台收到的数据包转发到 APRS-IS',
                aprsFwdIsRf: '网关 APRS-IS \u2192 RF',
                aprsFwdIsRfText: '把 APRS-IS 的数据包以 AFSK 经电台发出（需开启 RF 发送）',
                aprsFwdNrlIs: '网关 NRL \u2192 APRS-IS',
                aprsFwdNrlIsText: '把 NRL 网络下行收到的数据包转发到 APRS-IS',
                aprsFwdIsNrl: '网关 APRS-IS \u2192 NRL',
                aprsFwdIsNrlText: '把 APRS-IS 的数据包以 AFSK 经 NRL 网络发出（需开启 NRL 发送）',
                aprsFwdRfNrl: '网关 RF \u2192 NRL',
                aprsFwdRfNrlText: '把麦克风/电台收到的数据包经 NRL 网络发出（需开启 NRL 发送）',
                aprsFwdNrlRf: '网关 NRL \u2192 RF',
                aprsFwdNrlRfText: '把 NRL 网络收到的数据包以 AFSK 经电台发出（需开启 RF 发送）',
        aprsMessage: '手工发送 APRS 消息',
        aprsMessageHint: '已连接时经 APRS-IS 发送，同时以 AFSK 音频经所有已启用的通道发送。',
        aprsMsgDest: '收信呼号（A-Z 0-9 -，例如 BI4UMD-9）',
        aprsMsgText: '消息内容（最多 67 字节）',
        aprsMsgSend: '按开关发送',
        aprsMsgRf: '射频/扬声器发射',
        aprsMsgNrl: 'NRL 网络发射',
        aprsMsgIs: 'APRS-IS 发送',
        aprsMsgSent: '已发送',
        gpsLive: 'GPS 实时信息',
        gpsFixStatus: '定位状态',
        gpsSatellites: '卫星数量',
        gpsSatellitesUsed: '参与定位卫星数（GGA）',
        gpsSatellitesVisible: '可见卫星数（GSV）',
        gpsGsvUpdated: 'GSV 更新时间',
        gpsSatelliteSignals: '卫星信号（星座/编号、仰角、方位角、信噪比）',
        gpsNoSatelliteSignals: '暂无 GSV 卫星信号数据',
        gpsLatitude: '纬度',
        gpsLongitude: '经度',
        gpsSpeed: '速度',
        gpsCourse: '航向',
        gpsAltitude: '海拔',
        gpsAccuracy: '定位质量 / HDOP',
        gpsUpdated: 'NMEA 更新时间',
        gpsFixed: '已定位',
        gpsAcquiring: '定位中',
        aprsSettings: 'APRS 设置',
        aprsSettingsHint: '独立设置 APRS 呼号（留空则沿用 NRL 呼号）；APRS-IS 验证码自动计算。',
        aprsCallsign: 'APRS 呼号',
        aprsServer: 'APRS-IS 服务器',
        aprsPort: '端口',
        aprsSsid: 'SSID (0-15)',
        aprsSymbol: '符号 (表+代码)',
        aprsInterval: '信标间隔 (秒, 10-3600)',
        aprsPath: '射频路径',
        aprsLat: '默认纬度 (WGS-84 ddmm.mmmm 或十进制度，自动补N)',
        aprsLon: '默认经度 (WGS-84 dddmm.mmmm 或十进制度，自动补E)',
        aprsComment: '信标注释（最多 219 个 UTF-8 字节）',
        aprsBeaconNow: '按开关发信标',
        aprsBeaconRf: '射频/扬声器发射',
        aprsBeaconNrl: 'NRL 网络发射',
        aprsBeaconIs: 'APRS-IS 发送',
        aprsStations: '收到的台站',
        aprsStnCall: '呼号',
        aprsStnPos: '纬度/经度',
        aprsStnAlt: '高度',
        aprsStnDist: '距离',
        aprsStnSpeed: '速度',
        aprsStnCourse: '航向',
        aprsStnAge: '最后收到',
        aprsStnComment: '注释',
        aprsStnEmpty: '尚未收到台站。',
        mediaHeadline: '媒体/保姆',
        mediaIntro: '配置播放目标、保姆信标、网络收音机和 SMB 网络共享。',
        playback: '播放',
        musicTarget: '播放目标',
        musicTargetHint: '全局共用设置：音乐、保姆信标、网络收音机的播放都按它路由。',
        targetLocal: '本地扬声器',
        targetNet: 'NRL 网络',
        targetBoth: '本地 + 网络',
        espnowLabel: 'ESP-NOW 对讲',
        espnowText: '附近设备间脱网语音互通',
        espnowRxLabel: 'ESP-NOW 接收',
        espnowRxText: '发射关闭时也能听到对讲呼入',
        espnowCodec: 'ESP-NOW 语音编码 (发射)',
        nannyBeacon: '保姆信标',
        nannyBeaconHint: '每隔 N 分钟按播放目标播放一段信标音频。',
        beaconPath: '信标文件路径',
        beaconInterval: '间隔 (分钟, 1-1440)',
        beaconEnabledText: '信标已启用 (取消勾选并保存即停用)',
        netRadio: '网络收音机',
        radioUrl: '直播流地址 (http:// 或 https://)',
        radioPlay: '播放',
        radioStop: '停止',
        radioFavs: '收藏电台',
        radioFavName: '电台名称',
        radioFavUrl: '直播流地址 (http:// 或 https://)',
        radioFavAdd: '添加收藏',
        radioFavDelete: '删除',
        radioFavEmpty: '还没有收藏电台，在下方添加。',
        smbShare: '网络共享 (SMB)',
        smbServer: '服务器 (NAS / 电脑)',
        smbShareName: '共享名',
        smbUser: '用户名 (留空为来宾)',
        smbPassword: '密码',
        smbClear: '清除',
        musicLibrary: '音乐播放管理',
        musicPrev: '上一首',
        musicStop: '停止',
        musicNext: '下一首',
        musicRepeatList: '列表循环',
        musicRepeatOne: '单曲循环',
        musicUp: '返回上级',
        musicRefresh: '重新扫描',
        musicLoading: '正在载入...',
        musicPagePrev: '上一页',
        musicPageNext: '下一页',
        musicSourcesHint: '已挂载的 SMB、TF/SD 和 USB 会自动显示；点击文件夹进入，点击歌曲播放。',
        musicNoSources: '当前没有已挂载的存储来源。',
        musicNoEntries: '当前目录没有支持的歌曲或子目录。',
        musicScanning: '正在扫描目录，大型 SMB 目录可能需要一些时间…',
        musicScanFailed: '目录扫描超时或失败，请点击“重新扫描”重试。',
        musicStopped: '已停止',
        musicActionFailed: '播放操作失败',
        musicFavoriteNeedsSd: '收藏功能需要插入 TF/SD 卡',
        musicOutput: '音乐输出设备',
        outputSpk: '板载扬声器',
        outputBt: '蓝牙耳机 (A2DP)',
        voiceCodec: 'NRL 语音编码 (发送)',
        codecG711: 'G.711 8kHz (兼容)',
        codecOpus: 'Opus 16kHz 宽带',
        voiceLink: '语音链路',
        pttMode: 'PTT 模式',
        pttModeNrl: 'NRL 网络 PTT',
        pttModeEspnow: 'ESP-NOW PTT',
        pttModeFmo: 'FMO PTT',
        aiAssistant: 'AI 助手 (小智)',
        aiUrl: '服务器地址 (ws:// 或 wss://)',
        aiToken: '访问令牌 (Token)',
        aiEnabledText: '启用助手连接'
      }
};
Object.assign(translations.en, {
  sensorStatus: 'Sensors',
  radioConfig: 'RF Module',
  homeTitle: 'Overview',
  homeIntro: 'Live device telemetry and quick configuration.',
  navDashboard: 'Overview',
  navWifi: 'Wi-Fi',
  navNrl: 'NRL',
  navAudio: 'Audio',
  navMore: 'More',
  navGroupConn: 'Connectivity',
  navGroupRadio: 'Radio & Audio',
  navGroupSys: 'Peripherals & System',
  themeToggle: 'Theme',
  configApShort: 'AP',
  stationIpShort: 'STA',
  dashUptime: 'Uptime',
  dashCallerTitle: 'Current Caller',
  dashCallerLive: 'Receiving',
  dashCallerLast: 'Last Heard',
  dashCallerIdle: 'Standby',
  dashCallerHistory: 'Recent Heard',
  dashReboot: 'Reboot',
  dashRebootConfirm: 'Reboot the device now?',
  dashRebooting: 'Rebooting device, waiting to reconnect...',
  dashRebooted: 'Device is back online.',
  dashFactoryReset: 'Factory Reset',
  dashFactoryResetConfirm: 'Restore all settings to factory defaults?\n\nThis will erase Wi-Fi, callsign, NRL, audio, APRS, FMO and all other saved settings, then reboot into setup AP mode.',
  dashFactoryResetting: 'Erasing all settings and rebooting into setup AP mode...',
  dashNetTitle: 'Network',
  dashNrlTitle: 'NRL Link',
  dashDmrTitle: 'DMR AMBE+2',
  dashFmoTitle: 'FMO-V4 Link',
  dashSysTitle: 'System',
  dashManageWifi: 'Manage Wi-Fi ›',
  dashManageNrl: 'Configure NRL ›',
  dashManageDmr: 'Open DMR ›',
  dashManageFmo: 'Open FMO ›',
  dashManageAudio: 'Audio Settings ›',
  dashDmrTitle: 'DMR Link',
  commModeTitle: 'Communication Mode',
  commModeSub: 'Select active voice mode (NRL / DMR / FMO mutually exclusive)',
  nrlModeTitle: 'NRL Mode',
  dmrModeTitle: 'DMR Mode',
  fmoModeTitle: 'FMO Mode',
  featNrlDesc: 'NRL network voice link (default)',
  dmrConfig: 'DMR Config',
  featDmrDesc: 'BrandMeister / HBlink DMR digital voice',
  commModeSwitched: 'Communication mode switched',
  dashQuickNav: 'Quick Access',
  statusConnected: 'Connected',
  statusDisconnected: 'Offline',
  statusDisabled: 'Disabled',
  statusLinked: 'Linked',
  statusIdle: 'Idle',
  dashApOnly: 'AP mode only',
  dashHeapLabel: 'RAM',
  dashPsramLabel: 'PSRAM',
  wifiManualInput: 'Manual',
  wifiSelectMode: 'List',
  wifiManualPlaceholder: 'Enter SSID manually',
  wifiConnectingToast: 'Saved. Connecting to Wi-Fi...',
  setupTitle: 'Wi-Fi Quick Setup',
  setupTab1: 'Server',
  setupTab2: 'Callsign',
  setupTab3: 'Wi-Fi',
  setupStep1: '1. NRL Server & Port',
  setupStep1Hint: 'Default server is m.nrlptt.com (port 60050). Pick from list or enter a custom host.',
  setupNextToCallsign: 'Next: Callsign & SSID →',
  setupStep2: '2. Callsign & SSID',
  setupStep2Hint: 'Enter your amateur radio callsign (4-6 chars with a digit) and SSID (1-99).',
  setupCallsignPh: 'e.g. BG4XXX',
  setupPrevBtn: '← Back',
  setupNextToWifi: 'Next: Choose Wi-Fi →',
  setupStep3: '3. Wi-Fi Network & Password',
  setupScanBtn: 'Rescan',
  setupWifiPlaceholder: '-- Select a Wi-Fi network --',
  setupWifiManualOpt: 'Enter SSID manually (hidden network)...',
  setupWifiDropHint: 'Choose a nearby hotspot from the dropdown, or pick manual input.',
  setupManualSsidLabel: 'Wi-Fi Name (SSID)',
  setupInvalidHost: 'Please enter a valid NRL server host',
  setupInvalidPort: 'Server port must be 1–65535',
  setupInvalidCallsign: 'Callsign must be 4-6 letters/digits with at least one digit (e.g. BG4XXX)',
  setupInvalidSsid: 'SSID must be between 1 and 99',
  setupPassPlaceholder: 'Leave blank for open Wi-Fi',
  setupConnectBtn: 'Save & Connect Wi-Fi',
  setupConnectingMsg: 'Connecting to {ssid}...',
  setupConnectingSub: 'Scanning strongest signal & requesting IP (up to 15s)...',
  setupSuccessMsg: 'Wi-Fi Connected!',
  setupTimeoutMsg: 'Still connecting...',
  setupTimeoutSub: 'Please verify the password or signal strength; the device will keep retrying in the background.',
  setupEnterPortal: 'Open Management Console',
  setupSkipToConsole: 'Open full management console →',
  dashSetupTitle: 'Not connected to Wi-Fi',
  dashSetupDesc: 'Connect this device to your router to enable NRL / FMO / OTA.',
  dashSetupBtn: 'Quick Wi-Fi Setup',
  featModulesTitle: 'Feature Modules',
  featModulesHint: 'Optional extension modules are off by default; enable only what you use.',
  featFmoDesc: 'FMO-V4 voice link, server discovery and certificates',
  featAprsDesc: 'APRS-IS beacons, AFSK and iGate forwarding',
  featSigDesc: 'CW / MDC1200 / DTMF / CTCSS decode & transmit',
  featMediaDesc: 'ESP-NOW intercom, net radio, nanny beacon, SMB & AI',
  featSerialDesc: 'UART passthrough and external GPS NMEA',
  featEnabledToast: 'Module enabled',
  featDisabledToast: 'Module disabled',
  voiceMix: 'Voice Mix',
  voiceMixText: 'Mix multiple incoming voice streams (default: priority arbitration, first-come first-heard)',
  vox: 'VOX',
  voxEnable: 'Software VOX',
  voxEnableText: 'Key soft PTT when the mic level opens the gate',
  voxOpenDb: 'VOX Open Threshold (-80..-10 dBFS)',
  voxCloseDb: 'VOX Close Threshold (-90..-15 dBFS)',
  voxAttackMs: 'VOX Attack (0-500 ms)',
  voxHangMs: 'VOX Hang (100-3000 ms)',
  voxLevel: 'Mic level (live)',
  sqlPolarity: 'SQL Trigger Polarity',
  sql1Polarity: 'SQL1 Trigger Level',
  sql2Polarity: 'SQL2 Trigger Level',
  sqlTrigLow: 'Active Low',
  sqlTrigHigh: 'Active High',
  sqlPolarityText: 'Either input triggers uplink audio; active-low uses internal pull-up and active-high uses internal pull-down so floating inputs will not false-trigger.',
  pttOutputs: 'Radio PTT Outputs',
  pttOutputSelect: 'Active PTT Port',
  pttOut1: 'PTT1 (IO39)',
  pttOut2: 'PTT2 (IO38)',
  pttOutBoth: 'Both PTT1 & PTT2',
  ptt2Polarity: 'PTT2 (IO38) Trigger Level',
  ptt2PolarityText: 'Choose which PTT output drives the radio (default PTT1); inactive ports stay unasserted. IO39 is active-high; IO38 trigger level is selectable.',
  adcEqPresetHpf: 'Hardware Mute Filter',
  battery: 'Battery',
  batteryHint: 'Calibrate the on-board battery sense against a multimeter.',
  batteryRaw: 'Raw reading (mV)',
  batteryCalibrated: 'Calibrated (mV)',
  batteryActual: 'Measured by multimeter (mV) -- click Calibrate to fit the scale to this value',
  batteryCalibrate: 'Calibrate',
  batteryScale: 'Calibration scale (500-2000, where 1000 = no correction)',
});
Object.assign(translations.zh, {
  sensorStatus: '传感器',
  radioConfig: '射频模块',
  homeTitle: '状态概览',
  homeIntro: '设备实时运行状态与快捷配置入口。',
  navDashboard: '概览',
  navWifi: 'Wi-Fi',
  navNrl: 'NRL',
  navAudio: '音频',
  navMore: '更多',
  navGroupConn: '网络连接',
  navGroupRadio: '电台与音频',
  navGroupSys: '外设与系统',
  themeToggle: '切换主题',
  configApShort: '热点',
  stationIpShort: '联网',
  dashUptime: '已运行',
  dashCallerTitle: '当前来话呼号',
  dashCallerLive: '正在来话',
  dashCallerLast: '最近来话',
  dashCallerIdle: '守听中',
  dashCallerHistory: '近期通联记录',
  dashReboot: '重启设备',
  dashRebootConfirm: '确定立即重启设备吗？',
  dashRebooting: '设备正在重启，等待重新上线...',
  dashRebooted: '设备已重新上线。',
  dashFactoryReset: '恢复出厂设置',
  dashFactoryResetConfirm: '确定恢复出厂默认设置吗？\n\n将清空 Wi-Fi、呼号、NRL、音频、APRS、FMO 等全部已保存配置并重启设备，重启后请连接设备热点重新配网。',
  dashFactoryResetting: '正在恢复出厂默认设置并重启，重启后请连接设备热点重新配网...',
  dashNetTitle: '网络连接',
  dashNrlTitle: 'NRL 通联',
  dashDmrTitle: 'DMR AMBE+2',
  dashFmoTitle: 'FMO-V4 通联',
  dashSysTitle: '系统状态',
  dashManageWifi: '管理 Wi-Fi ›',
  dashManageNrl: '配置 NRL ›',
  dashManageDmr: '进入 DMR ›',
  dashManageFmo: '进入 FMO ›',
  dashManageAudio: '音频设置 ›',
  dashDmrTitle: 'DMR 通联',
  commModeTitle: '通联模式选择',
  commModeSub: 'NRL / DMR / FMO 三选一互斥运行，选中后自动启用模块并显示对应配置菜单',
  nrlModeTitle: 'NRL 模式',
  dmrModeTitle: 'DMR 模式',
  fmoModeTitle: 'FMO 模式',
  featNrlDesc: 'NRL 网络语音互联（默认）',
  dmrConfig: 'DMR 配置',
  featDmrDesc: '直连 BrandMeister / HBlink DMR 数字语音网络',
  commModeSwitched: '已切换通联模式',
  dashQuickNav: '快捷导航',
  statusConnected: '已连接',
  statusDisconnected: '未连接',
  statusDisabled: '已关闭',
  statusLinked: '在线',
  statusIdle: '空闲',
  dashApOnly: '仅热点模式',
  dashHeapLabel: '内存',
  dashPsramLabel: 'PSRAM',
  wifiManualInput: '手动输入',
  wifiSelectMode: '列表选择',
  wifiManualPlaceholder: '输入 Wi-Fi 名称 (SSID)',
  wifiConnectingToast: '已保存，正在尝试连接 Wi-Fi...',
  setupTitle: '快速配网向导',
  setupTab1: '服务器',
  setupTab2: '呼号',
  setupTab3: 'Wi-Fi',
  setupStep1: '1. 选择 NRL 服务器与端口',
  setupStep1Hint: '默认使用 m.nrlptt.com（端口 60050），也可点击下拉选择或自定义地址。',
  setupNextToCallsign: '下一步：配置呼号 →',
  setupStep2: '2. 配置呼号与 SSID',
  setupStep2Hint: '请输入 4~6 位业余无线电呼号（须含数字，如 BG4XXX）及 SSID（1~99）。',
  setupCallsignPh: '如 BG4XXX',
  setupPrevBtn: '← 上一步',
  setupNextToWifi: '下一步：选择 Wi-Fi →',
  setupStep3: '3. 选择 Wi-Fi 热点与密码',
  setupScanBtn: '刷新扫描',
  setupWifiPlaceholder: '-- 请选择附近 Wi-Fi 热点 --',
  setupWifiManualOpt: '手动输入热点名称（隐藏热点）...',
  setupWifiDropHint: '从下拉列表选择附近 Wi-Fi，或选最后一项手动输入。',
  setupManualSsidLabel: 'Wi-Fi 名称 (SSID)',
  setupInvalidHost: '请填写有效的 NRL 服务器地址',
  setupInvalidPort: '端口范围须为 1~65535',
  setupInvalidCallsign: '呼号须为 4~6 位字母数字且包含数字（如 BG4XXX）',
  setupInvalidSsid: 'SSID 须为 1~99 之间的整数',
  setupPassPlaceholder: '开放热点可留空',
  setupConnectBtn: '保存并连接 Wi-Fi',
  setupConnectingMsg: '正在连接 {ssid}...',
  setupConnectingSub: '正在保存配置并连接 Wi-Fi（约 3~15 秒）...',
  setupSuccessMsg: '配置已保存，Wi-Fi 连接成功！',
  setupTimeoutMsg: '配置已保存，仍在尝试连接 Wi-Fi...',
  setupTimeoutSub: '请检查密码是否正确或信号是否过弱；设备后台将继续重试。',
  setupEnterPortal: '进入设备管理首页',
  setupSkipToConsole: '跳过配网，进入完整管理后台 →',
  dashSetupTitle: '当前尚未连接 Wi-Fi',
  dashSetupDesc: '连接路由器后即可使用 NRL、FMO 与远程 OTA 升级。',
  dashSetupBtn: '立即快速配网',
  featModulesTitle: '扩展功能模块开关',
  featModulesHint: '扩展功能默认全局关闭，按需开启以节省系统资源（APRS-IS 与射频 AFSK 在全部通联模式下均可独立使用）。',
  featFmoDesc: 'FMO-V4 联网通联、服务器自动发现与身份证书',
  featAprsDesc: 'APRS-IS 位置信标、AFSK 调制解调与网关转发',
  featSigDesc: 'CW / MDC1200 / DTMF / 亚音编解码',
  featMediaDesc: 'ESP-NOW 对讲、网络电台、定时播报、SMB 与小智 AI',
  featSerialDesc: 'UART 透传与外接 GPS NMEA',
  featEnabledToast: '功能模块已开启',
  featDisabledToast: '功能模块已关闭',
  audioResetDefaults: '恢复默认值',
  audioExpertMode: '专家模式',
  voiceMix: '多路语音混音',
  voiceMixText: '多路语音混音播放（默认：优先级占用，先来先听）',
  vox: 'VOX 声控发射',
  voxEnable: '软件 VOX',
  voxEnableText: '麦克风电平超过开启门限时自动触发软 PTT',
  voxOpenDb: 'VOX 开启门限 (-80~-10 dBFS)',
  voxCloseDb: 'VOX 关闭门限 (-90~-15 dBFS)',
  voxAttackMs: 'VOX 触发延迟 (0-500 ms)',
  voxHangMs: 'VOX 保持时间 (100-3000 ms)',
  voxLevel: '麦克风实时电平',
  sqlPolarity: 'SQL 触发极性',
  sql1Polarity: 'SQL1 触发电平',
  sql2Polarity: 'SQL2 触发电平',
  sqlTrigLow: '低电平触发',
  sqlTrigHigh: '高电平触发',
  sqlPolarityText: '任意一路触发即向网络发送语音；低电平触发时内部上拉，高电平触发时内部下拉，未接线的输入悬空时不会误触发。',
  pttOutputs: '电台 PTT 输出',
  pttOutputSelect: '启用的 PTT 口',
  pttOut1: 'PTT1 (IO39)',
  pttOut2: 'PTT2 (IO38)',
  pttOutBoth: '两路同时',
  ptt2Polarity: 'PTT2 (IO38) 触发电平',
  ptt2PolarityText: '选择启用哪路 PTT 输出（默认 PTT1），未启用的口保持未触发电平；IO39 固定高电平触发，IO38 触发电平可选（默认高电平触发）。',
  adcEqPresetHpf: '硬件哑音过滤',
});

    function showToast(message, type) {
      const host = document.getElementById('toast-host');
      if (!host || !message) return;
      const el = document.createElement('div');
      el.className = 'toast' + (type ? ' ' + type : '');
      el.textContent = String(message);
      host.appendChild(el);
      while (host.children.length > 4) host.firstChild.remove();
      setTimeout(() => {
        el.classList.add('fade');
        setTimeout(() => el.remove(), 220);
      }, type === 'err' ? 4200 : 2400);
    }

    function toggleTheme() {
      const isDark = document.documentElement.dataset.theme === 'dark';
      const next = isDark ? 'light' : 'dark';
      document.documentElement.dataset.theme = next;
      try { localStorage.setItem('nrl_theme', next); } catch (_) {}
    }

    function openSidebar(open) {
      const sb = document.getElementById('app-sidebar');
      const bd = document.getElementById('drawer-backdrop');
      if (sb) sb.classList.toggle('open', !!open);
      if (bd) bd.classList.toggle('open', !!open);
    }

    function currentLang() {
      const saved = localStorage.getItem('nrl_lang');
      if (saved === 'zh' || saved === 'en') return saved;
      return navigator.language && navigator.language.toLowerCase().startsWith('zh') ? 'zh' : 'en';
    }

    function t(key) {
      const lang = currentLang();
      return (translations[lang] && translations[lang][key]) || translations.en[key] || key;
    }

    function applyLanguage(lang) {
      localStorage.setItem('nrl_lang', lang);
      document.documentElement.lang = lang === 'zh' ? 'zh-CN' : 'en';
      document.querySelectorAll('input[name="lang"]').forEach((r) => {
        r.checked = (r.value === lang);
      });
      document.querySelectorAll('[data-i18n]').forEach((el) => {
        const key = el.getAttribute('data-i18n');
        if (translations[lang] && translations[lang][key]) {
          el.textContent = translations[lang][key];
        }
      });
      document.querySelectorAll('[data-i18n-title]').forEach((el) => {
        const key = el.getAttribute('data-i18n-title');
        if (translations[lang] && translations[lang][key]) {
          el.title = translations[lang][key];
        }
      });
      document.querySelectorAll('[data-i18n-ph]').forEach((el) => {
        const key = el.getAttribute('data-i18n-ph');
        if (translations[lang] && translations[lang][key]) {
          el.placeholder = translations[lang][key];
        }
      });
      const h1 = document.querySelector('#app-content h1');
      if (h1 && h1.textContent) document.title = 'NRL-ESP32 · ' + h1.textContent;
      if (lastStatusSnapshot) renderStatusSnapshot(lastStatusSnapshot);
    }

    function syncDhcpFields() {
      const dhcp = document.getElementById('wifi-dhcp-enabled');
      if (!dhcp) return;
      document.querySelectorAll('.wifi-static-field').forEach((input) => {
        input.disabled = dhcp.checked;
      });
    }

    function toggleAudioExpert(enabled) {
      document.querySelectorAll('[data-audio-expert]').forEach((panel) => {
        panel.hidden = !enabled;
      });
    }

    function clampEqValue(value) {
      const text = String(value).trim();
      const n = text.toLowerCase().startsWith('0x') ? Number.parseInt(text.slice(2), 16) : Number(text);
      if (!Number.isFinite(n)) return 0;
      return Math.max(0, Math.min(1073741823, Math.round(n)));
    }

    function formatEqHex(value) {
      return '0x' + clampEqValue(value).toString(16).toUpperCase().padStart(8, '0');
    }

    function syncEqValue(slider) {
      const box = slider.parentElement.querySelector('.eq-value');
      if (box) box.value = formatEqHex(slider.value);
    }

    function syncEqSlider(box) {
      const slider = box.parentElement.querySelector('.eq-slider');
      const value = clampEqValue(box.value);
      box.value = formatEqHex(value);
      if (slider) slider.value = value;
    }

    // POST a form as application/x-www-form-urlencoded and return the parsed
    // JSON reply: { ok: bool, fields: { name: stored_value, ... } }
    // Server-side parseFormBody in wifi_config_portal.cpp only handles
    // urlencoded; using FormData would send multipart/form-data and every
    // field would be silently ignored. The server echoes back the just-saved
    // value of every submitted field so the caller can refresh inputs with
    // on-device truth without a page reload.
    function postForm(form) {
      if (!form) return Promise.resolve({ ok: false });
      const body = new URLSearchParams();
      // FormData walks the form's successful controls (skips unchecked
      // checkboxes, etc.) -- exactly the set we want urlencoded.
      for (const [k, v] of new FormData(form)) {
        body.append(k, v);
      }
      return fetch(form.action || window.location.href, {
        method: form.method ? form.method.toUpperCase() : 'POST',
        body,
        cache: 'no-store',
        credentials: 'same-origin',
        referrerPolicy: 'no-referrer',
      }).then((r) => r.json().then((data) => Object.assign({ ok: r.ok }, data)))
        .catch(() => ({ ok: false }));
    }

    function applyEchoFields(fields) {
      if (!fields) return;
      Object.keys(fields).forEach((name) => {
        const value = fields[name];
        const selector = 'input[name="' + name + '"], select[name="' + name + '"]';
        document.querySelectorAll(selector).forEach((input) => {
          if (input.type === 'checkbox') {
            input.checked = (value === '1' || value === 'true' || value === 'on');
          } else if (input !== document.activeElement) {
            // Don't fight the user mid-edit. Active field keeps their text;
            // they'll see the canonical value on next interaction.
            input.value = value;
          }
          if (input.classList.contains('auto-slider')) {
            syncAutoSliderValue(input);
          } else if (input.classList.contains('eq-slider')) {
            syncEqValue(input);
          }
        });
      });
      syncDhcpFields();
    }

    function postAndApply(form) {
      return postForm(form).then((reply) => {
        if (reply && reply.fields) applyEchoFields(reply.fields);
        // /save_media replies carry the favorite-station list so the page
        // reflects adds/deletes/tunes without a reload.
        if (reply && reply.favs) renderRadioFavs(reply.favs, reply.fav_cur);
        return reply;
      });
    }

    // Favorite net-radio stations. The list is rendered client-side from
    // window.RADIO_FAVS (initial page data) and from the JSON echoed by every
    // /save_media POST; rows post their action straight back to /save_media.
    function renderRadioFavs(favs, current) {
      const list = document.getElementById('radio-fav-list');
      if (!list || !Array.isArray(favs)) return;
      list.innerHTML = '';
      if (!favs.length) {
        const empty = document.createElement('span');
        empty.className = 'hint';
        empty.setAttribute('data-i18n', 'radioFavEmpty');
        empty.textContent = t('radioFavEmpty');
        list.appendChild(empty);
        return;
      }
      favs.forEach((fav, idx) => {
        const row = document.createElement('div');
        row.className = 'fav-row' + (idx === current ? ' current' : '');
        const text = document.createElement('div');
        text.className = 'fav-text';
        const name = document.createElement('span');
        name.className = 'fav-name';
        name.textContent = (idx === current ? '▶ ' : '') + (fav.name || fav.url);
        const url = document.createElement('span');
        url.className = 'fav-url mono';
        url.textContent = fav.url;
        text.appendChild(name);
        text.appendChild(url);
        row.appendChild(text);
        const play = document.createElement('button');
        play.type = 'button';
        play.className = 'btn-small';
        play.textContent = t('radioPlay');
        play.setAttribute('data-i18n', 'radioPlay');
        play.addEventListener('click', () => radioFavAction(play, 'fav_play', idx));
        const del = document.createElement('button');
        del.type = 'button';
        del.className = 'secondary btn-small';
        del.textContent = t('radioFavDelete');
        del.setAttribute('data-i18n', 'radioFavDelete');
        del.addEventListener('click', () => radioFavAction(del, 'fav_del', idx));
        row.appendChild(play);
        row.appendChild(del);
        list.appendChild(row);
      });
    }

    function radioFavAction(button, action, index) {
      button.disabled = true;
      const body = new URLSearchParams();
      body.append(action, String(index));
      fetch('/save_media', {
        method: 'POST',
        body,
        cache: 'no-store',
        credentials: 'same-origin',
        referrerPolicy: 'no-referrer',
      }).then((r) => r.json().then((data) => Object.assign({ ok: r.ok }, data)))
        .catch(() => ({ ok: false }))
        .then((reply) => {
          button.disabled = false;
          if (reply && reply.fields) applyEchoFields(reply.fields);
          if (reply && reply.favs) renderRadioFavs(reply.favs, reply.fav_cur);
        });
    }

    function addRadioFav(button) {
      const form = button ? button.form : null;
      if (!form) return;
      const flag = document.createElement('input');
      flag.type = 'hidden';
      flag.name = 'fav_add';
      flag.value = '1';
      form.appendChild(flag);
      button.disabled = true;
      postAndApply(form).then((reply) => {
        flag.remove();
        button.disabled = false;
        flashButtonFeedback(button, reply && reply.ok);
        if (reply && reply.ok) {
          form.querySelectorAll('input[name="fav_name"], input[name="fav_url"]').forEach((input) => {
            input.value = '';
          });
        }
      });
    }

    let musicLibraryOffset = 0;
    let musicLibraryPageSize = 64;
    let musicLibraryTotal = 0;
    let musicLibraryBusy = false;
    let musicScanPollTimer = null;

    function scheduleMusicScanPoll() {
      if (musicScanPollTimer !== null) return;
      musicScanPollTimer = setTimeout(() => {
        musicScanPollTimer = null;
        if (document.getElementById('music-library-list')) {
          musicLibraryPost('snapshot', null, true);
        }
      }, 1000);
    }

    function musicLibraryPost(action, index, quiet) {
      if (musicLibraryBusy && action === 'status') return Promise.resolve(null);
      const body = new URLSearchParams();
      body.append('action', action);
      body.append('offset', String(musicLibraryOffset));
      if (index !== undefined && index !== null) body.append('index', String(index));
      if (!quiet) musicLibraryBusy = true;
      return fetch('/media/playlist', {
        method: 'POST',
        body,
        cache: 'no-store',
        credentials: 'same-origin',
        referrerPolicy: 'no-referrer',
      }).then((r) => r.json().then((data) => Object.assign({ ok: r.ok }, data)))
        .catch(() => ({ ok: false }))
        .then((reply) => {
          if (reply && reply.scanning) {
            musicLibraryBusy = true;
            scheduleMusicScanPoll();
          } else {
            musicLibraryBusy = false;
          }
          if (reply) renderMusicLibrary(reply, action !== 'status');
          return reply;
        });
    }

    function musicPathBasename(path) {
      if (!path) return '';
      const slash = path.lastIndexOf('/');
      return slash >= 0 ? path.slice(slash + 1) : path;
    }

    function updateMusicPlayerStatus(data) {
      const status = document.getElementById('music-player-status');
      if (status) {
        status.textContent = data.playing
          ? '\u25b6 ' + musicPathBasename(data.playing_path)
          : t('musicStopped');
      }
      const repeat = document.getElementById('music-repeat-button');
      if (repeat) {
        const key = Number(data.repeat) === 1 ? 'musicRepeatOne' : 'musicRepeatList';
        repeat.setAttribute('data-i18n', key);
        repeat.textContent = t(key);
      }
      const up = document.getElementById('music-up-button');
      if (up) up.disabled = !!data.root;
    }

    function renderMusicLibrary(data, includeEntries) {
      updateMusicPlayerStatus(data || {});
      if (!data || data.ok === false) {
        const status = document.getElementById('music-player-status');
        if (status) status.textContent = t('musicActionFailed');
        return;
      }
      const path = document.getElementById('music-browser-path');
      if (path) path.textContent = data.root ? '/' : (data.dir || '/');
      const list = document.getElementById('music-library-list');
      const scanning = !!data.scanning;
      if (scanning && (!Array.isArray(data.dirs) || !Array.isArray(data.tracks))) {
        if (list) {
          list.innerHTML = '';
          const loading = document.createElement('span');
          loading.className = 'hint';
          loading.textContent = t('musicScanning');
          list.appendChild(loading);
        }
        const pagination = document.getElementById('music-pagination');
        if (pagination) pagination.hidden = true;
        scheduleMusicScanPoll();
        return;
      }
      if (!scanning && data.scan_ok === false) {
        if (list) {
          list.innerHTML = '';
          const failed = document.createElement('span');
          failed.className = 'hint';
          failed.textContent = t('musicScanFailed');
          list.appendChild(failed);
        }
        return;
      }
      if (!includeEntries || !Array.isArray(data.dirs) || !Array.isArray(data.tracks)) return;

      musicLibraryOffset = Number(data.offset) || 0;
      musicLibraryPageSize = Number(data.page_size) || 64;
      musicLibraryTotal = Number(data.total) || 0;
      if (!list) return;
      list.innerHTML = '';
      data.dirs.forEach((dir) => {
        const row = document.createElement('div');
        row.className = 'music-entry music-dir';
        const open = document.createElement('button');
        open.type = 'button';
        open.className = 'music-entry-main secondary';
        open.textContent = '\ud83d\udcc1 ' + (dir.name || '(dir)');
        open.addEventListener('click', () => musicLibraryAction('enter', dir.index));
        row.appendChild(open);
        list.appendChild(row);
      });
      data.tracks.forEach((track) => {
        const row = document.createElement('div');
        row.className = 'music-entry' + (track.current ? ' current' : '');
        const play = document.createElement('button');
        play.type = 'button';
        play.className = 'music-entry-main secondary';
        play.textContent = (track.current ? '\u25b6 ' : '\u266b ') + track.name;
        play.addEventListener('click', () => musicLibraryAction('play', track.index));
        row.appendChild(play);
        if (data.favorite_supported) {
          const fav = document.createElement('button');
          fav.type = 'button';
          fav.className = 'music-favorite secondary';
          fav.textContent = track.favorite ? '\u2605' : '\u2606';
          fav.title = track.favorite ? t('radioFavDelete') : t('radioFavAdd');
          fav.addEventListener('click', () => musicLibraryAction('favorite', track.index));
          row.appendChild(fav);
        }
        list.appendChild(row);
      });
      if (!data.dirs.length && !data.tracks.length && !scanning) {
        const empty = document.createElement('span');
        empty.className = 'hint';
        empty.textContent = data.root ? t('musicNoSources') : t('musicNoEntries');
        list.appendChild(empty);
      }
      if (scanning) {
        const loading = document.createElement('span');
        loading.className = 'hint';
        loading.textContent = t('musicScanning') + ' (' + musicLibraryTotal + ')';
        list.appendChild(loading);
        scheduleMusicScanPoll();
      }

      const pagination = document.getElementById('music-pagination');
      if (pagination) {
        pagination.hidden = musicLibraryTotal <= musicLibraryPageSize;
        const buttons = pagination.querySelectorAll('button');
        if (buttons[0]) buttons[0].disabled = musicLibraryOffset === 0;
        if (buttons[1]) buttons[1].disabled = musicLibraryOffset + musicLibraryPageSize >= musicLibraryTotal;
      }
      const pageStatus = document.getElementById('music-page-status');
      if (pageStatus && musicLibraryTotal > 0) {
        const last = Math.min(musicLibraryOffset + musicLibraryPageSize, musicLibraryTotal);
        pageStatus.textContent = (musicLibraryOffset + 1) + '-' + last + ' / ' + musicLibraryTotal;
      }
    }

    function musicLibraryAction(action, index) {
      const navigation = action === 'enter' || action === 'up' || action === 'refresh';
      if (musicLibraryBusy && !navigation) return;
      if (action === 'enter' || action === 'up' || action === 'refresh') musicLibraryOffset = 0;
      musicLibraryPost(action, index, false);
    }

    function musicLibraryPage(direction) {
      const next = musicLibraryOffset + direction * musicLibraryPageSize;
      musicLibraryOffset = Math.max(0, Math.min(next,
        Math.max(0, musicLibraryTotal - musicLibraryPageSize)));
      musicLibraryPost('snapshot', null, false);
    }

    function flashButtonFeedback(button, ok, okKey, failKey) {
      if (!button) return;
      const orig = button.textContent;
      const origI18n = button.getAttribute('data-i18n');
      button.removeAttribute('data-i18n');
      button.textContent = ok ? t(okKey || 'saved') : t(failKey || 'saveFailed');
      button.disabled = true;
      setTimeout(() => {
        button.textContent = orig;
        if (origI18n) button.setAttribute('data-i18n', origI18n);
        button.disabled = false;
      }, 1200);
    }

    function submitFormFromButton(form) {
      const button = form.querySelector('button[type="submit"]');
      if (button) button.disabled = true;
      postAndApply(form).then((reply) => {
        const ok = !!(reply && reply.ok);
        flashButtonFeedback(button, ok);
        if (ok) {
          const isWifi = form.id === 'wifi-connect-form';
          showToast(isWifi ? t('wifiConnectingToast') : t('saved'), 'ok');
          if (form.dataset.reloadOnSave === '1') {
            setTimeout(() => navigateTo(window.location.pathname, false), 320);
          }
        } else {
          showToast((reply && reply.error) ? reply.error : t('saveFailed'), 'err');
        }
      });
    }

    function submitEqSlider(slider) {
      syncEqValue(slider);
      postAndApply(slider.form).then((reply) => {
        if (reply && !reply.ok) showToast(reply.error || t('saveFailed'), 'err');
      });
    }

    window.applyAdcEqPreset = function (button) {
      const form = button ? button.form : null;
      if (!form) return;
      form.querySelectorAll('input[type="hidden"][name]').forEach((preset) => {
        document.querySelectorAll('input.eq-slider[name="' + preset.name + '"]').forEach((slider) => {
          slider.value = preset.value;
          syncEqValue(slider);
        });
      });
      button.disabled = true;
      postAndApply(form).then((reply) => {
        const ok = !!(reply && reply.ok);
        flashButtonFeedback(button, ok);
        showToast(ok ? t('saved') : t('saveFailed'), ok ? 'ok' : 'err');
      });
    };

    const kEs8311LvlDb = [
      '-30.1', '-24.1', '-20.6', '-18.1', '-16.1', '-14.5', '-13.2', '-12.0',
      '-11.0', '-10.1', '-9.3',  '-8.5',  '-7.8',  '-7.2',  '-6.6',  '-6.0',
    ];
    const kEs8311AmNgDb = [
      -96, -90, -84, -78, -72, -66, -60, -54,
      -51, -48, -45, -42, -39, -36, -33, -30,
    ];

    function formatAutoSliderValue(slider) {
      const v = Number(slider.value);
      const fmt = slider.dataset ? (slider.dataset.fmt || '') : '';
      if (!Number.isFinite(v) || !fmt) return String(slider.value);
      if (fmt === 'es8311_vol') {
        const db = (v - 191) * 0.5;
        return v + ' (' + (db > 0 ? '+' : '') + db.toFixed(1) + ' dB)';
      }
      if (fmt === 'es8311_pga') {
        const db = v * 3;
        return v + ' (' + (db > 0 ? '+' : '') + db + ' dB)';
      }
      if (fmt === 'es8311_scale') {
        const db = v * 6;
        return v + ' (' + (db > 0 ? '+' : '') + db + ' dB)';
      }
      if (fmt === 'es8311_ramp') {
        return v === 0 ? '0 (off)' : v + ' (0.25dB/' + (1 << (v + 1)) + 'LRCK)';
      }
      if (fmt === 'es8311_win') {
        return v + ' (0.25dB/' + (1 << (v + 1)) + 'LRCK)';
      }
      if (fmt === 'es8311_lvl') {
        const idx = Math.max(0, Math.min(15, Math.round(v)));
        return v + ' (' + kEs8311LvlDb[idx] + ' dBFS)';
      }
      if (fmt === 'es8311_amws') {
        return v + ' (' + (2048 * (v + 1)) + 'smp/' + (128 * (v + 1)) + 'ms)';
      }
      if (fmt === 'es8311_amng') {
        const idx = Math.max(0, Math.min(15, Math.round(v)));
        return v + ' (' + kEs8311AmNgDb[idx] + ' dB)';
      }
      if (fmt === 'es8311_amvol') {
        return v + ' (' + (-v * 4) + ' dB)';
      }
      if (fmt === 'hex2') {
        return v + ' (0x' + (v & 0xFF).toString(16).toUpperCase().padStart(2, '0') + ')';
      }
      return String(slider.value);
    }

    function syncAutoSliderValue(slider) {
      const box = slider.parentElement.querySelector('.eq-value');
      if (box) box.value = formatAutoSliderValue(slider);
    }

    function submitAutoSlider(slider) {
      syncAutoSliderValue(slider);
      postAndApply(slider.form).then((reply) => {
        if (reply && !reply.ok) showToast(reply.error || t('saveFailed'), 'err');
      });
    }

    function submitSwitch(input) {
      postAndApply(input.form).then((reply) => {
        const ok = !!(reply && reply.ok);
        showToast(ok ? t('saved') : ((reply && reply.error) || t('saveFailed')), ok ? 'ok' : 'err');
      });
    }

    // Post a form plus one extra action flag (e.g. radio_play=1). Needed
    // because postForm serialises FormData without the clicked submit
    // button, so action buttons are type="button" with an onclick instead.
    function submitFormAction(button, name, okKey, failKey) {
      const form = button ? button.form : null;
      if (!form) return;
      const flag = document.createElement('input');
      flag.type = 'hidden';
      flag.name = name;
      flag.value = '1';
      form.appendChild(flag);
      button.disabled = true;
      postAndApply(form).then((reply) => {
        flag.remove();
        button.disabled = false;
        const ok = !!(reply && reply.ok);
        flashButtonFeedback(button, ok, okKey, failKey);
        showToast(ok ? t(okKey || 'saved') : ((reply && reply.error) || t(failKey || 'saveFailed')), ok ? 'ok' : 'err');
        if (ok && form.dataset.reloadOnSave === '1') {
          setTimeout(() => navigateTo(window.location.pathname, false), 320);
        }
      });
    }

    function toggleWifiManualInput() {
      const select = document.getElementById('wifi-ssid-select');
      const manual = document.getElementById('wifi-ssid-manual');
      const btn = document.getElementById('wifi-manual-toggle');
      if (!select || !manual || !btn) return;
      const enteringManual = manual.hidden;
      if (enteringManual) {
        if (!manual.value && select.value) manual.value = select.value;
        select.hidden = true;
        select.removeAttribute('name');
        manual.hidden = false;
        manual.setAttribute('name', 'wifi_ssid');
        btn.setAttribute('data-i18n', 'wifiSelectMode');
        btn.textContent = t('wifiSelectMode');
        manual.focus();
      } else {
        manual.hidden = true;
        manual.removeAttribute('name');
        select.hidden = false;
        select.setAttribute('name', 'wifi_ssid');
        btn.setAttribute('data-i18n', 'wifiManualInput');
        btn.textContent = t('wifiManualInput');
      }
    }

    async function scanWifi() {
      const status = document.getElementById('scan-status');
      const select = document.getElementById('wifi-ssid-select');
      status.textContent = t('scanning');
      try {
        const res = await fetch('/scan', {cache: 'no-store'});
        if (!res.ok) throw new Error('scan failed');
        const items = await res.json();
        renderWifiOptions(select, items);
        status.textContent = items.length ? (t('foundPrefix') + items.length + t('foundSuffix')) : t('noneFound');
      } catch (e) {
        status.textContent = t('scanFailed');
      }
    }

    function renderWifiOptions(select, items) {
      let foundSelected = false;
      const selected = select ? select.value : '';
      if (select) {
        select.innerHTML = '';
        const placeholder = document.createElement('option');
        placeholder.value = '';
        placeholder.textContent = t('selectWifi');
        placeholder.setAttribute('data-i18n', 'selectWifi');
        select.appendChild(placeholder);
      }
      if (!Array.isArray(items)) {
        if (select) select.value = selected;
        return;
      }
      items.forEach((item) => {
        if (!item || !item.ssid) return;
        const label = item.label || item.ssid;
        if (select) {
          const opt = document.createElement('option');
          opt.value = item.ssid;
          opt.textContent = label;
          select.appendChild(opt);
          if (item.ssid === selected) foundSelected = true;
        }
      });
      if (select && selected && !foundSelected) {
        const opt = document.createElement('option');
        opt.value = selected;
        opt.textContent = selected;
        select.appendChild(opt);
      }
      if (select) select.value = selected;
    }

    function platformServerHost(value) {
      const host = String(value || '').trim();
      const withReportingPort = host.match(/^(.+):(\d+)$/);
      return withReportingPort ? withReportingPort[1] : host;
    }

    function setServerListStatus(key, count) {
      const status = document.getElementById('nrl-server-status');
      if (!status) return;
      status.removeAttribute('data-i18n');
      status.textContent = t(key).replace('{count}', String(count || 0));
    }

    function findNrlServerOption(host) {
      const list = document.getElementById('nrl-server-options');
      if (!list) return null;
      const value = String(host || '').trim();
      if (!value) return null;
      return Array.prototype.find.call(list.options, (opt) => opt.value === value) || null;
    }

    function syncNrlServerPort() {
      const host = document.getElementById('nrl-server-host');
      const port = document.getElementById('nrl-server-port');
      if (!host || !port) return;
      const selected = findNrlServerOption(host.value);
      if (selected && selected.dataset.port) port.value = selected.dataset.port;
      updateNrlServerCurrent();
    }

    function updateNrlServerCurrent() {
      const host = document.getElementById('nrl-server-host');
      const current = document.getElementById('nrl-server-current');
      if (!host || !current) return;
      const value = String(host.value || '').trim();
      if (!value) {
        current.textContent = t('currentNrlServer') + ': ---';
        return;
      }
      const option = findNrlServerOption(value);
      const name = option && option.dataset.name ? option.dataset.name : '';
      current.textContent = t('currentNrlServer') + ': ' +
                            (name ? name + ' (' + value + ')' : value);
    }

    function renderNrlServers(payload, currentHost, currentPort) {
        const list = document.getElementById('nrl-server-options');
        const servers = (payload && payload.data && Array.isArray(payload.data.items)
          ? payload.data.items
          : payload && Array.isArray(payload.data) ? payload.data : [])
          .filter((item) => item && !item.hidden && platformServerHost(item.host) &&
                            Number(item.port) > 0 && Number(item.port) <= 65535)
          .sort((a, b) => (Number(a.sort_order) || 0) - (Number(b.sort_order) || 0));
        if (!servers.length) throw new Error('empty server list');
        list.innerHTML = '';
        servers.forEach((server) => {
          const host = platformServerHost(server.host);
          const serverPort = String(server.port);
          const option = document.createElement('option');
          option.value = host;
          option.dataset.port = serverPort;
          option.dataset.name = String(server.name || '');
          option.label = String(server.name || host) + ' · ' + host + ':' + serverPort +
                         ' · ' + String(Number(server.online) || 0) + '/' +
                         String(Number(server.total) || 0);
          list.appendChild(option);
        });
        if (currentHost && !findNrlServerOption(currentHost)) {
          const option = document.createElement('option');
          option.value = currentHost;
          option.dataset.port = currentPort;
          option.label = currentHost + ':' + currentPort;
          list.insertBefore(option, list.firstChild);
        }
        updateNrlServerCurrent();
        if (nrlServerSuggestVisible()) renderNrlServerSuggest();
        return servers.length;
    }

    let nrlSuggestActive = -1;
    let nrlSuggestFiltering = false;

    function nrlServerSuggestRows() {
      const suggest = document.getElementById('nrl-server-suggest');
      if (!suggest) return [];
      return Array.prototype.slice.call(suggest.children);
    }

    function nrlServerSuggestVisible() {
      const suggest = document.getElementById('nrl-server-suggest');
      return !!suggest && !suggest.hidden;
    }

    function setActiveNrlServerRow(index) {
      const rows = nrlServerSuggestRows();
      nrlSuggestActive = index;
      rows.forEach((row, i) => {
        row.classList.toggle('active', i === index);
        if (i === index && row.scrollIntoView) row.scrollIntoView({block: 'nearest'});
      });
    }

    function renderNrlServerSuggest(applyFilter) {
      const suggest = document.getElementById('nrl-server-suggest');
      const host = document.getElementById('nrl-server-host');
      if (!suggest || !host) return;
      const useFilter = (applyFilter !== undefined) ? !!applyFilter : nrlSuggestFiltering;
      const curVal = String(host.value || '').trim();
      const typed = useFilter ? curVal.toLowerCase() : '';
      const list = document.getElementById('nrl-server-options');
      const options = list ? Array.prototype.filter.call(list.options, (opt) =>
        !typed || opt.value.toLowerCase().includes(typed) ||
        String(opt.label || '').toLowerCase().includes(typed)) : [];
      suggest.innerHTML = '';
      let currentRow = null;
      options.forEach((opt) => {
        const isCurrent = (opt.value === curVal);
        const row = document.createElement('div');
        row.className = 'nrl-server-row' + (isCurrent ? ' current' : '');
        row.setAttribute('role', 'option');
        row.dataset.value = opt.value;
        row.dataset.port = opt.dataset.port || '';
        row.textContent = (isCurrent ? '\u2713 ' : '') + (opt.label || opt.value);
        suggest.appendChild(row);
        if (isCurrent) currentRow = row;
      });
      nrlSuggestActive = -1;
      if (!useFilter && currentRow && currentRow.scrollIntoView) {
        setTimeout(() => currentRow.scrollIntoView({block: 'nearest'}), 0);
      }
    }

    function openNrlServerSuggest(applyFilter) {
      const suggest = document.getElementById('nrl-server-suggest');
      if (!suggest) return;
      nrlSuggestFiltering = !!applyFilter;
      renderNrlServerSuggest(nrlSuggestFiltering);
      suggest.hidden = false;
    }

    function closeNrlServerSuggest() {
      const suggest = document.getElementById('nrl-server-suggest');
      if (!suggest) return;
      suggest.hidden = true;
      nrlSuggestActive = -1;
      nrlSuggestFiltering = false;
    }

    function pickNrlServerRow(row) {
      const host = document.getElementById('nrl-server-host');
      if (!host || !row) return;
      host.value = row.dataset.value || '';
      if (row.dataset.port) {
        const port = document.getElementById('nrl-server-port');
        if (port) port.value = row.dataset.port;
      }
      closeNrlServerSuggest();
      updateNrlServerCurrent();
      if (host.form && !host.form.dataset.setupForm) submitFormFromButton(host.form);
    }

    async function loadNrlServers() {
      const host = document.getElementById('nrl-server-host');
      const port = document.getElementById('nrl-server-port');
      if (!host || !port) return;
      const isSetupForm = !!(host.form && host.form.dataset.setupForm);
      const currentHost = host.value;
      const currentPort = port.value;
      let lastAutoSaved = null;
      host.addEventListener('change', () => {
        syncNrlServerPort();
        const value = String(host.value || '').trim();
        // Auto-save only when an entry is picked from the server list; a
        // manually typed custom host/IP is saved via the Save button.
        if (!isSetupForm && value && findNrlServerOption(value) && value !== lastAutoSaved && host.form) {
          lastAutoSaved = value;
          submitFormFromButton(host.form);
        }
      });
      // Clicking or focusing shows ALL servers; typing/modifying filters live.
      host.addEventListener('focus', () => openNrlServerSuggest(false));
      host.addEventListener('click', () => {
        if (!nrlServerSuggestVisible()) openNrlServerSuggest(false);
      });
      host.addEventListener('input', () => openNrlServerSuggest(true));
      host.addEventListener('blur', () => setTimeout(closeNrlServerSuggest, 140));
      const toggleBtn = document.getElementById('nrl-server-toggle');
      if (toggleBtn) {
        toggleBtn.addEventListener('mousedown', (e) => e.preventDefault());
        toggleBtn.addEventListener('click', () => {
          if (nrlServerSuggestVisible() && !nrlSuggestFiltering) {
            closeNrlServerSuggest();
          } else {
            host.focus();
            openNrlServerSuggest(false);
          }
        });
      }
      host.addEventListener('keydown', (event) => {
        if (event.key === 'ArrowDown' || event.key === 'ArrowUp') {
          event.preventDefault();
          if (!nrlServerSuggestVisible()) {
            openNrlServerSuggest(false);
            return;
          }
          const rows = nrlServerSuggestRows();
          if (!rows.length) return;
          const delta = event.key === 'ArrowDown' ? 1 : -1;
          setActiveNrlServerRow((nrlSuggestActive + delta + rows.length) % rows.length);
        } else if (event.key === 'Enter') {
          if (nrlServerSuggestVisible() && nrlSuggestActive >= 0) {
            event.preventDefault();
            pickNrlServerRow(nrlServerSuggestRows()[nrlSuggestActive]);
          }
        } else if (event.key === 'Escape') {
          closeNrlServerSuggest();
        }
      });
      const suggest = document.getElementById('nrl-server-suggest');
      if (suggest) {
        // Prevent input blur before click registers (desktop & mobile)
        suggest.addEventListener('mousedown', (event) => event.preventDefault());
        suggest.addEventListener('click', (event) => {
          const row = event.target.closest ? event.target.closest('.nrl-server-row') : null;
          if (row) pickNrlServerRow(row);
        });
        suggest.addEventListener('mouseover', (event) => {
          const row = event.target.closest ? event.target.closest('.nrl-server-row') : null;
          if (!row) return;
          const index = nrlServerSuggestRows().indexOf(row);
          if (index >= 0) setActiveNrlServerRow(index);
        });
      }
      const current = document.getElementById('nrl-server-current');
      if (current) {
        const openPicker = () => {
          host.focus();
          openNrlServerSuggest(false);
        };
        current.addEventListener('click', openPicker);
        current.addEventListener('keydown', (event) => {
          if (event.key === 'Enter' || event.key === ' ') openPicker();
        });
      }
      let cachedCount = 0;
      try {
        const cached = await fetch('/nrl/servers', {cache: 'no-store'});
        if (cached.ok) {
          cachedCount = renderNrlServers(await cached.json(), currentHost, currentPort);
          setServerListStatus('serverListCached', cachedCount);
        }
      } catch (_) {}
      // In offline AP setup wizard, keep the local cache + default m.nrlptt.com
      // without stalling on an HTTPS refresh that has no internet route yet.
      if (isSetupForm) return;
      const controller = new AbortController();
      const timer = setTimeout(() => controller.abort(), 12000);
      try {
        // The platform endpoint does not expose browser CORS headers. Ask the
        // board to perform the HTTPS request against its current NRL hostname;
        // the response is atomically cached in LittleFS for LCD/Web reuse.
        const response = await fetch('/nrl/servers/refresh', {
          cache: 'no-store', credentials: 'same-origin', referrerPolicy: 'no-referrer',
          signal: controller.signal,
        });
        if (!response.ok) throw new Error('HTTP ' + response.status);
        const payload = await response.json();
        const count = renderNrlServers(payload, currentHost, currentPort);
        setServerListStatus('serverListLoaded', count);
      } catch (error) {
        if (!cachedCount) setServerListStatus('serverListFailed', 0);
      } finally {
        clearTimeout(timer);
      }
    }

    function enforceUtf8ByteLimit(input) {
      const max = Number(input.dataset.maxUtf8Bytes) || 0;
      if (!max || typeof TextEncoder === 'undefined') return;
      const encoder = new TextEncoder();
      while (input.value && encoder.encode(input.value).length > max) {
        input.value = input.value.slice(0, -1);
      }
    }

    let lastStatusSnapshot = null;
    let activePollers = [];
    let pjaxInFlight = null;
    let voxPollAbort = null;
    let voxLastMeterPct = 0;
    let voxLastTextAt = 0;
    let voxLastActive = null;

    function stopPagePollers() {
      activePollers.forEach((p) => { p.stop(); });
      activePollers = [];
      if (voxPollAbort) {
        try { voxPollAbort.abort(); } catch (_) {}
        voxPollAbort = null;
      }
      voxLastMeterPct = 0;
      voxLastTextAt = 0;
      voxLastActive = null;
      if (musicScanPollTimer !== null) {
        clearTimeout(musicScanPollTimer);
        musicScanPollTimer = null;
      }
    }

    // Serialized async poller: schedules the next tick only after the previous
    // request finishes so a brief Wi-Fi hiccup never queues overlapping requests.
    function addPoller(fn, intervalMs) {
      let timer = null;
      let stopped = false;
      let inFlight = false;
      const schedule = () => {
        if (stopped || timer !== null) return;
        timer = setTimeout(tick, intervalMs);
      };
      const tick = () => {
        timer = null;
        if (stopped || inFlight) return;
        if (document.hidden) return;
        inFlight = true;
        Promise.resolve().then(fn).catch(() => {}).finally(() => {
          inFlight = false;
          if (!stopped && !document.hidden) schedule();
        });
      };
      const entry = {
        kick: () => {
          if (stopped || document.hidden) return;
          if (timer !== null) {
            clearTimeout(timer);
            timer = null;
          }
          tick();
        },
        stop: () => {
          stopped = true;
          if (timer !== null) {
            clearTimeout(timer);
            timer = null;
          }
        },
      };
      activePollers.push(entry);
      tick();
    }

    function formatUptime(sec) {
      const s = Math.max(0, Math.floor(Number(sec) || 0));
      const d = Math.floor(s / 86400);
      const h = Math.floor((s % 86400) / 3600);
      const m = Math.floor((s % 3600) / 60);
      if (d > 0) return d + 'd ' + h + 'h ' + m + 'm';
      if (h > 0) return h + 'h ' + m + 'm';
      return m + 'm ' + (s % 60) + 's';
    }

    function formatKb(bytes) {
      const n = Number(bytes) || 0;
      if (n >= 1048576) return (n / 1048576).toFixed(2) + ' MB';
      return Math.round(n / 1024) + ' KB';
    }

    function setPillState(el, state) {
      if (!el) return;
      el.classList.remove('ok', 'warn', 'err');
      if (state) el.classList.add(state);
    }

    function renderStatusSnapshot(s) {
      if (!s) return;
      lastStatusSnapshot = s;
      // Topbar live pills
      const pWifi = document.getElementById('pill-wifi');
      const pWifiTxt = document.getElementById('pill-wifi-text');
      if (pWifi && pWifiTxt) {
        if (s.sta_connected) {
          setPillState(pWifi, 'ok');
          pWifiTxt.textContent = s.wifi_rssi ? ('Wi-Fi ' + s.wifi_rssi + 'dBm') : 'Wi-Fi';
        } else if (!s.wifi_enabled) {
          setPillState(pWifi, '');
          pWifiTxt.textContent = 'Wi-Fi OFF';
        } else {
          setPillState(pWifi, 'warn');
          pWifiTxt.textContent = s.ap_active ? 'AP' : 'Wi-Fi';
        }
      }
      const pNrl = document.getElementById('pill-nrl');
      const pNrlTxt = document.getElementById('pill-nrl-text');
      if (pNrl && pNrlTxt) {
        setPillState(pNrl, s.nrl_linked ? 'ok' : '');
        pNrlTxt.textContent = s.nrl_linked ? ('NRL · ' + (s.voice_codec || 'G.711')) : 'NRL';
      }
      const pPtt = document.getElementById('pill-ptt');
      if (pPtt) pPtt.hidden = !s.ptt_active;
      const pSql = document.getElementById('pill-sql');
      if (pSql) pSql.hidden = !s.sql_active;
      const pRx = document.getElementById('pill-rx');
      const pRxTxt = document.getElementById('pill-rx-text');
      const rxInfo = s.rx || null;
      if (pRx && pRxTxt) {
        if (rxInfo && rxInfo.active && rxInfo.callsign) {
          pRx.hidden = false;
          pRxTxt.textContent = (rxInfo.source ? (rxInfo.source + ' · ') : 'RX · ') + rxInfo.callsign;
        } else {
          pRx.hidden = true;
        }
      }
      const pBatt = document.getElementById('pill-batt');
      if (pBatt) {
        if (s.has_battery && s.battery_mv > 0) {
          pBatt.hidden = false;
          pBatt.textContent = (s.battery_mv / 1000).toFixed(2) + 'V';
        } else {
          pBatt.hidden = true;
        }
      }
      const hSta = document.getElementById('header-sta-ip');
      if (hSta) hSta.textContent = s.sta_ip || t('statusDisconnected');

      // Wi-Fi page live banner
      const wBarPill = document.getElementById('wifi-bar-pill');
      const wBarState = document.getElementById('wifi-bar-state');
      const wBarDetail = document.getElementById('wifi-bar-detail');
      if (wBarPill && wBarState && wBarDetail) {
        if (s.wifi_connected) {
          setPillState(wBarPill, 'ok');
          wBarState.textContent = t('statusConnected');
          wBarDetail.textContent = (s.wifi_ssid || '--') + ' · ' + (s.sta_ip || '--') +
            (s.wifi_rssi ? ' · ' + s.wifi_rssi + ' dBm' : '');
        } else if (s.cellular && s.cellular.connected) {
          setPillState(wBarPill, 'ok');
          wBarState.textContent = '4G ' + t('statusConnected');
          wBarDetail.textContent = (s.cellular.operator || '4G') + ' · ' + (s.cellular.ip || '--') +
            (s.cellular.rssi_dbm ? ' · ' + s.cellular.rssi_dbm + ' dBm' : '');
        } else if (s.sta_connected) {
          setPillState(wBarPill, 'ok');
          wBarState.textContent = t('statusConnected');
          wBarDetail.textContent = (s.sta_ip || '--');
        } else if (!s.wifi_enabled) {
          setPillState(wBarPill, '');
          wBarState.textContent = t('statusDisabled');
          wBarDetail.textContent = 'Wi-Fi OFF';
        } else {
          setPillState(wBarPill, 'warn');
          wBarState.textContent = t('statusDisconnected');
          wBarDetail.textContent = (s.ap_active ? ('AP: ' + (s.ap_ssid || s.ap_ip)) : t('dashApOnly'));
        }
      }
      if (s.cellular && s.cellular.supported) {
        const cPill = document.getElementById('cell4g-pill');
        const cState = document.getElementById('cell4g-state');
        const cDetail = document.getElementById('cell4g-detail');
        const cMeta = document.getElementById('cell4g-meta');
        if (cPill && cState) {
          setPillState(cPill, s.cellular.connected ? 'ok' : (s.cellular.enabled ? 'warn' : ''));
          cState.textContent = s.cellular.state || '--';
        }
        if (cDetail) {
          cDetail.textContent = (s.cellular.operator || '--') + ' · ' + (s.cellular.ip || '--') +
            (s.cellular.rssi_dbm ? ' · ' + s.cellular.rssi_dbm + ' dBm' : '');
        }
        if (cMeta) {
          cMeta.textContent = 'Model: ' + (s.cellular.model || '--') +
            ' · IMEI: ' + (s.cellular.imei || '--') +
            ' · ICCID: ' + (s.cellular.iccid || '--');
        }
      }

      // Setup page live bar & connection tracker
      const sPill = document.getElementById('setup-status-pill');
      const sTxt = document.getElementById('setup-status-text');
      const sDet = document.getElementById('setup-status-detail');
      if (sPill && sTxt && sDet) {
        if (s.sta_connected) {
          setPillState(sPill, 'ok');
          sTxt.textContent = t('statusConnected');
          sDet.textContent = (s.wifi_ssid || '--') + ' · ' + (s.sta_ip || '--') +
            (s.wifi_rssi ? ' · ' + s.wifi_rssi + ' dBm' : '');
          if (setupConnectingTarget) {
            setupConnectingTarget = '';
            const lanUrl = s.sta_ip ? ('http://' + s.sta_ip + '/') : '/';
            showSetupResult('ok', t('setupSuccessMsg'),
              (s.wifi_ssid || '') + ' · IP ' + (s.sta_ip || '--') +
              (s.wifi_rssi ? ' · ' + s.wifi_rssi + ' dBm' : '') +
              (s.sta_ip ? (' · ' + lanUrl) : ''), true);
          }
        } else {
          setPillState(sPill, 'warn');
          sTxt.textContent = t('statusDisconnected');
          sDet.textContent = 'AP ' + (s.ap_ip || '192.168.4.1');
        }
      }

      // Sync global feature modules visibility & switches
      if (s.features) {
        applyFeaturesVisibility(s.features);
      }

      // Dashboard cards
      const dBanner = document.getElementById('dash-setup-banner');
      if (dBanner) dBanner.hidden = !!s.sta_connected;
      if (!document.getElementById('dash-root')) return;
      const setTxt = (id, v) => { const e = document.getElementById(id); if (e) e.textContent = v; };
      setTxt('dash-callsign', s.active_callsign || ((s.callsign || '---') + '-' + String(s.callsign_ssid || 0)));
      setTxt('dash-board-pill', s.board || 'NRL-ESP32');
      setTxt('dash-uptime', formatUptime(s.uptime_s));
      const dPtt = document.getElementById('dash-ptt');
      if (dPtt) dPtt.hidden = !s.ptt_active;
      const dSql = document.getElementById('dash-sql');
      if (dSql) dSql.hidden = !s.sql_active;

      // Live caller / last heard panel
      const cPanel = document.getElementById('dash-caller-panel');
      if (cPanel) {
        const rx = s.rx || {};
        const isLive = !!rx.active;
        const call = rx.callsign || '';
        cPanel.classList.toggle('is-live', isLive);
        setPillState(document.getElementById('dash-caller-pill'), isLive ? 'ok' : (call ? 'warn' : ''));
        setTxt('dash-caller-state', isLive ? t('dashCallerLive') : (call ? t('dashCallerLast') : t('dashCallerIdle')));
        setTxt('dash-caller-call', call || '--');
        const metaParts = [];
        if (rx.source) metaParts.push(rx.source);
        if (rx.dmr_id) metaParts.push('ID ' + rx.dmr_id);
        if (rx.tg_id) metaParts.push((rx.private_call ? 'PC ' : 'TG ') + rx.tg_id);
        if (rx.slot) metaParts.push('TS' + rx.slot);
        if (rx.codec) metaParts.push(rx.codec);
        setTxt('dash-caller-meta', metaParts.join(' · '));

        if (!window._nrlCallerHistory) window._nrlCallerHistory = [];
        if (call && (isLive || window._nrlCallerHistory.length === 0)) {
          const hist = window._nrlCallerHistory;
          const nowStr = new Date().toTimeString().slice(0, 8);
          const key = (rx.source || '') + '|' + call;
          if (hist.length === 0 || hist[0].key !== key) {
            hist.unshift({ key: key, call: call, src: rx.source || '', time: nowStr });
            if (hist.length > 5) hist.length = 5;
          } else if (isLive) {
            hist[0].time = nowStr;
          }
        }
        const hHost = document.getElementById('dash-caller-history');
        if (hHost) {
          const hist = window._nrlCallerHistory || [];
          hHost.textContent = '';
          if (hist.length === 0) {
            const sp = document.createElement('span');
            sp.className = 'hint';
            sp.textContent = '--';
            hHost.appendChild(sp);
          } else {
            hist.forEach((item) => {
              const chip = document.createElement('span');
              chip.className = 'caller-chip';
              const strong = document.createElement('strong');
              strong.textContent = item.call;
              chip.appendChild(strong);
              if (item.src) {
                const s1 = document.createElement('small');
                s1.textContent = item.src;
                chip.appendChild(s1);
              }
              const s2 = document.createElement('small');
              s2.textContent = item.time;
              chip.appendChild(s2);
              hHost.appendChild(chip);
            });
          }
        }
      }

      setPillState(document.getElementById('dash-wifi-pill'),
        s.sta_connected ? 'ok' : (s.wifi_enabled ? 'warn' : ''));
      setTxt('dash-wifi-state', s.sta_connected ? t('statusConnected')
        : (s.wifi_enabled ? t('statusDisconnected') : t('statusDisabled')));
      setTxt('dash-wifi-ssid', s.sta_connected ? (s.wifi_ssid || s.sta_ip || '--')
        : (s.ap_active ? (s.ap_ssid || 'AP') : (s.wifi_ssid || '--')));
      setTxt('dash-wifi-detail', s.sta_connected
        ? ('IP ' + (s.sta_ip || '--') + (s.wifi_rssi ? ' · ' + s.wifi_rssi + ' dBm' : ''))
        : ('AP ' + (s.ap_ip || '--')));

      setPillState(document.getElementById('dash-nrl-pill'), s.nrl_linked ? 'ok' : '');
      setTxt('dash-nrl-state', s.nrl_linked ? t('statusLinked') : t('statusDisconnected'));
      setTxt('dash-nrl-server', s.server_host ? (s.server_host + ':' + s.server_port) : '--');
      setTxt('dash-nrl-detail', (s.voice_codec || 'G.711') + ' · ' + (s.callsign || '---') + '-' + (s.callsign_ssid || 0));

      setPillState(document.getElementById('dash-fmo-pill'),
        s.fmo_connected ? 'ok' : (s.fmo_enabled ? 'warn' : ''));
      setTxt('dash-fmo-state', s.fmo_connected ? t('statusConnected')
        : (s.fmo_enabled ? t('statusDisconnected') : t('statusDisabled')));
      setTxt('dash-fmo-server', s.fmo_server || '--');
      setTxt('dash-fmo-detail', s.fmo_tx ? 'TX → FMO' : (s.fmo_enabled ? 'RX / Monitor' : t('statusIdle')));

      setPillState(document.getElementById('dash-dmr-pill'),
        s.dmr_connected ? 'ok' : (s.dmr_active ? 'warn' : ''));
      setTxt('dash-dmr-state', s.dmr_connected ? t('statusConnected')
        : (s.dmr_active ? (s.dmr_state || t('statusDisconnected')) : t('statusIdle')));
      setTxt('dash-dmr-server', s.dmr_host || '--');
      setTxt('dash-dmr-detail', 'TG ' + (s.dmr_tg || 0) + ' · TS' + (s.dmr_slot || 2) + ' CC' + (s.dmr_cc || 1));

      if (s.comm_mode) {
        const cur = String(s.comm_mode).toLowerCase();
        document.querySelectorAll('input[name="comm_mode"]').forEach((r) => {
          r.checked = (r.value === cur);
        });
        document.querySelectorAll('.mode-card[data-mode-card]').forEach((card) => {
          card.classList.toggle('is-active', card.getAttribute('data-mode-card') === cur);
        });
      }

      const dBatt = document.getElementById('dash-batt-pill');
      if (dBatt) {
        if (s.has_battery && s.battery_mv > 0) {
          dBatt.hidden = false;
          dBatt.textContent = (s.battery_mv / 1000).toFixed(2) + 'V';
        } else {
          dBatt.hidden = true;
        }
      }
      setTxt('dash-mem-main', t('dashHeapLabel') + ' ' + formatKb(s.heap_free));
      setTxt('dash-mem-detail', t('dashPsramLabel') + ' ' + formatKb(s.psram_free) + ' · ' + (s.board || ''));
    }

    async function fetchApiStatus() {
      try {
        const r = await fetch('/api/status', { cache: 'no-store' });
        if (!r.ok) return;
        renderStatusSnapshot(await r.json());
      } catch (_) {}
    }

    async function fetchVoxLevel() {
      const el = document.getElementById('vox-level');
      if (!el) return;
      const ctrl = new AbortController();
      voxPollAbort = ctrl;
      const timeoutId = setTimeout(() => ctrl.abort(), 1200);
      try {
        const r = await fetch('/vox_level', { cache: 'no-store', signal: ctrl.signal });
        if (!r.ok) return;
        const j = await r.json();
        const meter = (typeof j.meter_db === 'number')
          ? j.meter_db
          : ((typeof j.aes17_db === 'number') ? j.aes17_db : (j.level_db || -90));
        const pk = (typeof j.peak_db === 'number') ? j.peak_db : meter;
        const pct = (db) => Math.max(0, Math.min(100, ((db + 60) / 60) * 100));
        const meterPct = pct(meter);
        const fill = document.getElementById('vox-meter-fill');
        const peak = document.getElementById('vox-meter-peak');
        const badge = document.getElementById('vox-tx-badge');
        if (fill) {
          fill.style.transitionDuration = (meterPct >= voxLastMeterPct) ? '45ms' : '110ms';
          fill.style.width = meterPct.toFixed(1) + '%';
        }
        voxLastMeterPct = meterPct;
        if (peak) peak.style.left = pct(pk).toFixed(1) + '%';
        const active = !!j.active;
        if (badge) badge.hidden = !active;
        const now = performance.now();
        if (voxLastTextAt === 0 || active !== voxLastActive || (now - voxLastTextAt) >= 180) {
          el.textContent = 'AES17 ' + meter.toFixed(1) + ' | Peak(2s) ' + pk.toFixed(1) + ' dBFS';
          voxLastTextAt = now;
          voxLastActive = active;
        }
      } catch (_) {
      } finally {
        clearTimeout(timeoutId);
        if (voxPollAbort === ctrl) voxPollAbort = null;
      }
    }

    function fmtNum(v, suffix, digits) {
      if (v === null || v === undefined || !Number.isFinite(Number(v))) return '-';
      return Number(v).toFixed(digits === undefined ? 0 : digits) + (suffix || '');
    }

    function renderGpsInfo(gps) {
      const panel = document.getElementById('gps-live-panel');
      if (!panel) return;
      const connected = !!(gps && gps.connected);
      panel.hidden = !connected;
      if (!connected) return;
      const fixed = !!gps.fix;
      const set = (id, val) => { const e = document.getElementById(id); if (e) e.textContent = val; };
      set('gps-live-state', 'NMEA: OK');
      set('gps-live-fix', fixed ? t('gpsFixed') : t('gpsAcquiring'));
      set('gps-live-satellites', gps.satellites === undefined ? '-' : String(gps.satellites));
      set('gps-live-visible', gps.visible_satellites === undefined ? '-' : String(gps.visible_satellites));
      set('gps-live-latitude', fixed ? fmtNum(gps.lat, '', 6) : '-');
      set('gps-live-longitude', fixed ? fmtNum(gps.lon, '', 6) : '-');
      set('gps-live-speed', fixed ? fmtNum(gps.speed, ' km/h', 1) : '-');
      set('gps-live-course', fixed ? fmtNum(gps.course, '\u00b0', 0) : '-');
      set('gps-live-altitude', fixed ? fmtNum(gps.alt, ' m', 1) : '-');
      let quality = gps.quality === undefined ? '-' : 'Q=' + gps.quality;
      if (gps.hdop !== undefined) quality += ' / HDOP=' + fmtNum(gps.hdop, '', 1);
      set('gps-live-accuracy', quality);
      set('gps-live-updated', fmtNum(Number(gps.age_ms) / 1000, ' s', 1));
      set('gps-live-gsv-updated', gps.gsv_age_ms === undefined ? '-' : fmtNum(Number(gps.gsv_age_ms) / 1000, ' s', 1));
      const signals = Array.isArray(gps.satellite_signals) ? gps.satellite_signals.slice() : [];
      signals.sort((a, b) => Number(b.snr) - Number(a.snr));
      set('gps-live-signals', signals.length ? signals.map((s) => {
        const id = String(s.talker || '--') + String(s.prn).padStart(2, '0');
        const elv = Number(s.elevation) >= 0 ? s.elevation + '\u00b0' : '--';
        const az = Number(s.azimuth) >= 0 ? s.azimuth + '\u00b0' : '--';
        const snr = Number(s.snr) >= 0 ? s.snr + ' dB-Hz' : '--';
        return id + '  EL ' + elv + '  AZ ' + az + '  SNR ' + snr;
      }).join('\n') : t('gpsNoSatelliteSignals'));
    }

    async function fetchAprsAndGps() {
      const hasAprs = !!document.getElementById('aprs-stn-body');
      const hasGps = !!document.getElementById('gps-live-panel');
      if (!hasAprs && !hasGps) return;
      try {
        const r = await fetch('/aprs/stations', { cache: 'no-store' });
        if (!r.ok) return;
        const data = await r.json();
        if (!data) return;
        renderGpsInfo(data.gps_info);
        const body = document.getElementById('aprs-stn-body');
        if (!body || !Array.isArray(data.stations)) return;
        const st = document.getElementById('aprs-stn-status');
        if (st) {
          st.textContent = (data.net ? 'APRS-IS: OK' : 'APRS-IS: --') +
            '  GPS: ' + (data.gps ? 'FIX' : (data.gps_info && data.gps_info.connected ? 'DATA' : '--')) +
            '  RX: ' + data.rx + '  TX: ' + data.tx;
        }
        body.innerHTML = '';
        if (!data.stations.length) {
          const tr = document.createElement('tr');
          const td = document.createElement('td');
          td.colSpan = 9;
          td.className = 'hint';
          td.textContent = t('aprsStnEmpty');
          tr.appendChild(td);
          body.appendChild(tr);
          return;
        }
        data.stations.forEach((s) => {
          const tr = document.createElement('tr');
          const cell = (txt) => { const td = document.createElement('td'); td.textContent = txt; tr.appendChild(td); };
          cell(s.name);
          cell(fmtNum(s.lat, '', 4) + ', ' + fmtNum(s.lon, '', 4));
          cell(fmtNum(s.alt, ' m'));
          cell(fmtNum(s.dist, ' km', 1));
          const spd = (s.spd !== null && s.spd !== undefined) ? fmtNum(s.spd, ' km/h')
            : ((s.dspd !== null && s.dspd !== undefined) ? '~' + fmtNum(s.dspd, ' km/h') : '-');
          cell(spd);
          cell(s.crs ? (s.crs % 360) + '\u00b0' : '-');
          cell(s.rf ? 'RF' : 'IS');
          cell(s.age < 60 ? s.age + 's' : Math.floor(s.age / 60) + 'm');
          cell(s.cmt || '');
          body.appendChild(tr);
        });
      } catch (_) {}
    }

    function applyFeaturesVisibility(feats) {
      if (!feats) return;
      Object.keys(feats).forEach((name) => {
        const on = !!feats[name];
        document.querySelectorAll('[data-feature="' + name + '"]').forEach((el) => {
          el.hidden = !on;
        });
        document.querySelectorAll('input[data-feature-toggle="' + name + '"]').forEach((cb) => {
          if (cb !== document.activeElement) cb.checked = on;
        });
      });
    }

    function setCommMode(mode) {
      document.querySelectorAll('.mode-card[data-mode-card]').forEach((card) => {
        card.classList.toggle('is-active', card.getAttribute('data-mode-card') === mode);
      });
      const body = new URLSearchParams({ mode });
      fetch('/api/comm_mode', { method: 'POST', body, cache: 'no-store' })
        .then((r) => r.json())
        .then((res) => {
          if (!res || !res.ok) throw new Error((res && res.error) || t('saveFailed'));
          if (res.features) applyFeaturesVisibility(res.features);
          showToast(t('commModeSwitched') + ': ' + String(res.comm_mode || mode).toUpperCase(), 'ok');
          fetchApiStatus();
        })
        .catch((err) => showToast((err && err.message) || t('saveFailed'), 'err'));
    }

    function togglePortalFeature(checkbox) {
      const name = checkbox && checkbox.getAttribute('data-feature-toggle');
      if (!name) return;
      const enabled = !!checkbox.checked;
      checkbox.disabled = true;
      const body = new URLSearchParams({ feature: name, enabled: enabled ? '1' : '0' });
      fetch('/api/features', { method: 'POST', body, cache: 'no-store' })
        .then((r) => r.json())
        .then((res) => {
          if (!res || !res.ok) throw new Error((res && res.error) || t('saveFailed'));
          if (res.features) applyFeaturesVisibility(res.features);
          showToast(enabled ? t('featEnabledToast') : t('featDisabledToast'), 'ok');
        })
        .catch((err) => {
          checkbox.checked = !enabled;
          showToast((err && err.message) || t('saveFailed'), 'err');
        })
        .finally(() => {
          checkbox.disabled = false;
        });
    }

    function systemAction(action) {
      if (action === 'reboot' && !confirm(t('dashRebootConfirm'))) return;
      if (action === 'factory_reset' && !confirm(t('dashFactoryResetConfirm'))) return;
      const body = new URLSearchParams({ action });
      fetch('/api/system', { method: 'POST', body, cache: 'no-store' })
        .then((r) => r.json())
        .then((res) => {
          if (!res || !res.ok) throw new Error((res && res.error) || t('saveFailed'));
          if (action === 'factory_reset') {
            stopPagePollers();
            showToast(t('dashFactoryResetting'), 'ok');
            return;
          }
          showToast(t('dashRebooting'), 'ok');
          let tries = 0;
          const waitBack = () => {
            if (++tries > 25) return;
            fetch('/ping?_=' + Date.now(), { cache: 'no-store' })
              .then((r) => {
                if (r.ok) {
                  showToast(t('dashRebooted'), 'ok');
                  fetchApiStatus();
                } else {
                  setTimeout(waitBack, 1800);
                }
              }).catch(() => setTimeout(waitBack, 1800));
          };
          setTimeout(waitBack, 3000);
        })
        .catch((err) => showToast(err.message || t('saveFailed'), 'err'));
    }

    function updateActiveNav(path) {
      const norm = (path || '/').split('?')[0] || '/';
      document.querySelectorAll('.sidebar-nav a[data-path], .bottom-nav a[data-path]').forEach((a) => {
        a.classList.toggle('active', a.getAttribute('data-path') === norm);
      });
    }

    let setupConnectingTarget = '';
    let setupWatchTimer = null;
    let setupCurrentStep = 1;

    function showSetupResult(kind, msg, sub, showEnter) {
      const box = document.getElementById('setup-result-box');
      const m = document.getElementById('setup-result-msg');
      const s = document.getElementById('setup-result-sub');
      const actions = document.getElementById('setup-result-actions');
      if (!box) return;
      box.hidden = false;
      box.classList.remove('ok', 'warn');
      if (kind) box.classList.add(kind);
      if (m) m.textContent = msg || '';
      if (s) s.textContent = sub || '';
      if (actions) actions.hidden = !showEnter;
    }

    function toggleSetupPassword(btn) {
      const input = document.getElementById('setup-password');
      if (!input) return;
      input.type = (input.type === 'password') ? 'text' : 'password';
      if (btn) btn.style.opacity = (input.type === 'text') ? '1' : '0.75';
    }

    function isValidSetupCallsign(raw) {
      const s = String(raw || '').trim();
      const m = /^([A-Za-z0-9]{4,6})(?:-([0-9]{1,2}))?$/.exec(s);
      return !!m && /[0-9]/.test(m[1]);
    }

    function setupValidateStep(step, requireCallsign) {
      if (step === 1) {
        const hostEl = document.getElementById('nrl-server-host');
        const portEl = document.getElementById('nrl-server-port');
        const host = hostEl ? hostEl.value.trim() : '';
        const port = portEl ? Number(portEl.value) : 0;
        if (!host) {
          showToast(t('setupInvalidHost'), 'err');
          if (hostEl) hostEl.focus();
          return false;
        }
        if (!Number.isInteger(port) || port < 1 || port > 65535) {
          showToast(t('setupInvalidPort'), 'err');
          if (portEl) portEl.focus();
          return false;
        }
        return true;
      }
      if (step === 2) {
        const csEl = document.getElementById('setup-callsign');
        const ssidEl = document.getElementById('setup-callsign-ssid');
        const cs = csEl ? csEl.value.trim() : '';
        const ssidVal = ssidEl ? String(ssidEl.value).trim() : '';
        if (csEl && cs) csEl.value = cs.toUpperCase();
        if (cs) {
          if (!isValidSetupCallsign(cs)) {
            showToast(t('setupInvalidCallsign'), 'err');
            if (csEl) csEl.focus();
            return false;
          }
        } else if (requireCallsign) {
          showToast(t('setupInvalidCallsign'), 'err');
          if (csEl) csEl.focus();
          return false;
        }
        if (ssidVal) {
          const n = Number(ssidVal);
          if (!Number.isInteger(n) || n < 1 || n > 99) {
            showToast(t('setupInvalidSsid'), 'err');
            if (ssidEl) ssidEl.focus();
            return false;
          }
        }
        return true;
      }
      return true;
    }

    function setupUpdateSummary() {
      const chip = document.getElementById('setup-summary-chip');
      if (!chip) return;
      const host = ((document.getElementById('nrl-server-host') || {}).value || 'm.nrlptt.com').trim();
      const port = ((document.getElementById('nrl-server-port') || {}).value || '60050').trim();
      const cs = ((document.getElementById('setup-callsign') || {}).value || '').trim().toUpperCase();
      const ssid = ((document.getElementById('setup-callsign-ssid') || {}).value || '').trim();
      const ident = cs ? (cs + (ssid ? '-' + ssid : '')) : '--';
      chip.textContent = ident + ' \u00b7 ' + host + ':' + port;
    }

    function setupGoStep(step, validateCurrent) {
      const target = Math.max(1, Math.min(3, Number(step) || 1));
      if (validateCurrent && target > setupCurrentStep) {
        if (!setupValidateStep(setupCurrentStep, true)) return;
      }
      setupCurrentStep = target;
      document.querySelectorAll('#setup-wifi-form [data-step-pane]').forEach((pane) => {
        pane.hidden = (Number(pane.getAttribute('data-step-pane')) !== target);
      });
      document.querySelectorAll('#setup-stepper .setup-step').forEach((btn) => {
        const s = Number(btn.getAttribute('data-step'));
        btn.classList.toggle('active', s === target);
        btn.classList.toggle('done', s < target);
      });
      if (target === 3) {
        setupUpdateSummary();
      }
    }

    function onSetupWifiSelectChange() {
      const sel = document.getElementById('setup-wifi-select');
      const wrap = document.getElementById('setup-manual-ssid-wrap');
      const ssidInput = document.getElementById('setup-ssid');
      const passInput = document.getElementById('setup-password');
      if (!sel || !ssidInput) return;
      const val = sel.value;
      if (val === '__manual__') {
        if (wrap) wrap.hidden = false;
        ssidInput.focus();
      } else {
        if (wrap) wrap.hidden = true;
        if (val && ssidInput.value !== val && passInput && passInput.value === passInput.defaultValue) {
          passInput.value = '';
        }
        ssidInput.value = val;
        if (val && passInput) passInput.focus();
      }
    }

    function syncSetupWifiInit() {
      const sel = document.getElementById('setup-wifi-select');
      const wrap = document.getElementById('setup-manual-ssid-wrap');
      const ssidInput = document.getElementById('setup-ssid');
      if (!sel || !ssidInput) return;
      if (sel.value === '__manual__') {
        if (wrap) wrap.hidden = false;
      } else if (sel.value) {
        ssidInput.value = sel.value;
        if (wrap) wrap.hidden = true;
      } else {
        // Count real AP options (excluding placeholder "" and "__manual__").
        let apCount = 0;
        for (let i = 0; i < sel.options.length; i++) {
          const v = sel.options[i].value;
          if (v && v !== '__manual__') apCount++;
        }
        if (apCount === 0) {
          sel.value = '__manual__';
          if (wrap) wrap.hidden = false;
        } else if (wrap) {
          wrap.hidden = true;
        }
      }
    }

    async function setupScanWifi() {
      const btn = document.getElementById('setup-scan-btn');
      const status = document.getElementById('setup-scan-status');
      const sel = document.getElementById('setup-wifi-select');
      const ssidInput = document.getElementById('setup-ssid');
      if (btn) btn.disabled = true;
      if (status) status.textContent = t('scanning');
      try {
        const r = await fetch('/scan', { cache: 'no-store' });
        if (!r.ok) throw new Error('scan failed');
        const items = await r.json();
        const curSsid = ssidInput ? ssidInput.value.trim() : '';
        if (sel) {
          sel.innerHTML = '';
          const ph = document.createElement('option');
          ph.value = '';
          ph.setAttribute('data-i18n', 'setupWifiPlaceholder');
          ph.textContent = t('setupWifiPlaceholder');
          sel.appendChild(ph);
          let matched = false;
          if (Array.isArray(items)) {
            items.forEach((item) => {
              if (!item || !item.ssid) return;
              const opt = document.createElement('option');
              opt.value = item.ssid;
              const rssi = Number(item.rssi);
              opt.textContent = Number.isFinite(rssi)
                ? (item.ssid + ' (' + rssi + ' dBm)')
                : item.ssid;
              if (curSsid && item.ssid === curSsid) {
                opt.selected = true;
                matched = true;
              }
              sel.appendChild(opt);
            });
          }
          if (curSsid && !matched) {
            const savedOpt = document.createElement('option');
            savedOpt.value = curSsid;
            savedOpt.textContent = curSsid;
            savedOpt.selected = true;
            sel.appendChild(savedOpt);
          }
          const manualOpt = document.createElement('option');
          manualOpt.value = '__manual__';
          manualOpt.setAttribute('data-i18n', 'setupWifiManualOpt');
          manualOpt.textContent = t('setupWifiManualOpt');
          sel.appendChild(manualOpt);
          syncSetupWifiInit();
        }
        if (status) {
          status.textContent = (Array.isArray(items) && items.length)
            ? (t('foundPrefix') + items.length + t('foundSuffix'))
            : t('noneFound');
        }
      } catch (_) {
        if (status) status.textContent = t('scanFailed');
      } finally {
        if (btn) btn.disabled = false;
      }
    }

    function submitSetupForm(form) {
      if (!setupValidateStep(1, false)) {
        setupGoStep(1, false);
        return;
      }
      if (!setupValidateStep(2, false)) {
        setupGoStep(2, false);
        return;
      }
      const sel = document.getElementById('setup-wifi-select');
      const ssidInput = document.getElementById('setup-ssid');
      const btn = document.getElementById('setup-submit-btn');
      if (sel && sel.value && sel.value !== '__manual__' && ssidInput) {
        ssidInput.value = sel.value;
      }
      const ssid = ssidInput ? ssidInput.value.trim() : '';
      if (!ssid) {
        showToast(t('wifiManualPlaceholder'), 'err');
        if (sel && sel.value !== '__manual__') sel.focus();
        else if (ssidInput) ssidInput.focus();
        return;
      }
      if (btn) btn.disabled = true;
      postAndApply(form).then((reply) => {
        if (btn) btn.disabled = false;
        if (!reply || !reply.ok) {
          showToast((reply && reply.error) || t('saveFailed'), 'err');
          return;
        }
        setupConnectingTarget = ssid;
        showToast(t('wifiConnectingToast'), 'ok');
        showSetupResult('', t('setupConnectingMsg').replace('{ssid}', ssid), t('setupConnectingSub'), false);
        if (setupWatchTimer) clearTimeout(setupWatchTimer);
        let polls = 0;
        const pollConn = () => {
          if (!setupConnectingTarget) return;
          fetchApiStatus();
          if (++polls < 14) {
            setupWatchTimer = setTimeout(pollConn, 1500);
          } else if (setupConnectingTarget) {
            showSetupResult('warn', t('setupTimeoutMsg'), t('setupTimeoutSub'), true);
          }
        };
        setupWatchTimer = setTimeout(pollConn, 1800);
      });
    }

    function initPageWidgets() {
      stopPagePollers();
      const isSetup = !!document.getElementById('setup-root');
      const content = document.getElementById('app-content');
      const activePath = (content && content.getAttribute('data-page')) || window.location.pathname;
      updateActiveNav(activePath);
      applyLanguage(currentLang());
      if (isSetup) {
        loadNrlServers();
        syncSetupWifiInit();
        setupGoStep(1, false);
        const setupForm = document.getElementById('setup-wifi-form');
        if (setupForm) {
          setupForm.addEventListener('submit', (e) => {
            e.preventDefault();
            submitSetupForm(setupForm);
          });
        }
        addPoller(fetchApiStatus, 2500);
        return;
      }
      syncDhcpFields();
      loadNrlServers();

      const favDataEl = document.getElementById('radio-favs-data');
      if (favDataEl) {
        try {
          const parsed = JSON.parse(favDataEl.textContent || '{}');
          if (Array.isArray(parsed.favs)) {
            renderRadioFavs(parsed.favs, parsed.cur);
            applyLanguage(currentLang());
          }
        } catch (_) {}
      } else if (window.RADIO_FAVS) {
        renderRadioFavs(window.RADIO_FAVS, window.RADIO_FAV_CUR);
        applyLanguage(currentLang());
      }

      if (document.getElementById('music-player-panel')) {
        musicLibraryPost('snapshot', null, false);
        addPoller(() => musicLibraryPost('status', null, true), 3000);
      }
      if (document.getElementById('vox-level')) {
        addPoller(fetchVoxLevel, 100);
      }
      if (document.getElementById('aprs-stn-body') || document.getElementById('gps-live-panel')) {
        addPoller(fetchAprsAndGps, 1500);
      }

      // Status poller: 1s on Dashboard for live caller display, 3s elsewhere.
      const statusInterval = document.getElementById('dash-root') ? 1000 : 3000;
      addPoller(fetchApiStatus, statusInterval);

      const expert = document.getElementById('audio-expert-mode');
      if (expert) {
        expert.checked = false;
        toggleAudioExpert(false);
      }
      document.querySelectorAll('input.auto-slider').forEach((slider) => {
        syncAutoSliderValue(slider);
      });
      document.querySelectorAll('[data-max-utf8-bytes]').forEach((input) => {
        enforceUtf8ByteLimit(input);
        input.addEventListener('input', () => enforceUtf8ByteLimit(input));
      });
      const scope = content || document;
      scope.querySelectorAll('form').forEach((form) => {
        form.addEventListener('submit', (e) => {
          e.preventDefault();
          submitFormFromButton(form);
        });
      });
      const wifiSelect = document.getElementById('wifi-ssid-select');
      if (wifiSelect) {
        wifiSelect.addEventListener('change', () => {
          const passInput = wifiSelect.form ? wifiSelect.form.querySelector('input[name="wifi_password"]') : null;
          if (passInput && passInput.value === passInput.defaultValue) {
            passInput.value = '';
          }
        });
      }
    }

    async function navigateTo(url, pushHistory) {
      const container = document.getElementById('app-content');
      if (!container) {
        window.location.href = url;
        return;
      }
      if (pjaxInFlight) {
        try { pjaxInFlight.abort(); } catch (_) {}
      }
      const ctrl = new AbortController();
      pjaxInFlight = ctrl;
      container.classList.add('is-loading');
      openSidebar(false);
      try {
        const res = await fetch(url, { cache: 'no-store', credentials: 'same-origin', signal: ctrl.signal });
        if (!res.ok) throw new Error('HTTP ' + res.status);
        const html = await res.text();
        const doc = new DOMParser().parseFromString(html, 'text/html');
        const next = doc.getElementById('app-content');
        if (!next) {
          window.location.href = url;
          return;
        }
        container.innerHTML = next.innerHTML;
        container.setAttribute('data-page', next.getAttribute('data-page') || url);
        if (doc.title) document.title = doc.title;
        if (pushHistory !== false) {
          history.pushState({ pjax: true, url }, '', url);
        }
        window.scrollTo(0, 0);
        initPageWidgets();
      } catch (err) {
        if (err && err.name === 'AbortError') return;
        window.location.href = url;
      } finally {
        if (pjaxInFlight === ctrl) pjaxInFlight = null;
        container.classList.remove('is-loading');
      }
    }

    function initShellOnce() {
      const openBtn = document.getElementById('sidebar-open');
      const closeBtn = document.getElementById('sidebar-close');
      const moreBtn = document.getElementById('bottom-more');
      const backdrop = document.getElementById('drawer-backdrop');
      if (openBtn) openBtn.addEventListener('click', () => openSidebar(true));
      if (closeBtn) closeBtn.addEventListener('click', () => openSidebar(false));
      if (moreBtn) moreBtn.addEventListener('click', () => openSidebar(true));
      if (backdrop) backdrop.addEventListener('click', () => openSidebar(false));

      document.addEventListener('click', (e) => {
        if (e.defaultPrevented || e.button !== 0 || e.metaKey || e.ctrlKey || e.shiftKey || e.altKey) return;
        const link = e.target && e.target.closest ? e.target.closest('a[data-nav="1"]') : null;
        if (!link) return;
        const href = link.getAttribute('href');
        if (!href || href.startsWith('http://') || href.startsWith('https://')) return;
        e.preventDefault();
        if (href === window.location.pathname) {
          openSidebar(false);
          return;
        }
        navigateTo(href, true);
      });

      window.addEventListener('popstate', () => {
        navigateTo(window.location.pathname + window.location.search, false);
      });

      document.addEventListener('visibilitychange', () => {
        if (!document.hidden) {
          activePollers.forEach((p) => p.kick());
        }
      });

      document.querySelectorAll('input[name="lang"]').forEach((r) => {
        r.addEventListener('change', function () {
          if (this.checked) {
            applyLanguage(this.value);
            updateNrlServerCurrent();
          }
        });
      });
    }

    function initPortal() {
      initShellOnce();
      initPageWidgets();
    }

    if (document.readyState === 'loading') {
      document.addEventListener('DOMContentLoaded', initPortal);
    } else {
      initPortal();
    }
