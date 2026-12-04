/* ReverseProxyAll (RPA) — Embedded DSH Desktop Material 3 Indigo Drawer
 * Shadow DOM isolated, zero external assets, zero eval(), zero emoji.
 */
(function () {
  'use strict';
  if (window.__RPA_DSH_WIDGET_MOUNTED__) return;
  window.__RPA_DSH_WIDGET_MOUNTED__ = true;

  // Material Symbols Rounded (weight 400) offline inline SVG paths (Apache-2.0)
  const ICON_PATHS = {
    swap_horiz: 'm194-323 100 100q9 9 9 21t-9 21q-9 9-21 9t-21-9L101-332q-5-5-7-10t-2-11q0-6 2-11t7-10l151-151q9-9 21-9t21 9q9 9 9 21t-9 21L194-383h286q13 0 21.5 8.5T510-353q0 13-8.5 21.5T480-323H194Zm572-254H480q-13 0-21.5-8.5T450-607q0-13 8.5-21.5T480-637h286L666-737q-9-9-9-21t9-21q9-9 21-9t21 9l151 151q5 5 7 10t2 11q0 6-2 11t-7 10L708-435q-9 9-21 9t-21-9q-9-9-9-21t9-21l100-100Z',
    content_copy: 'M300-200q-24 0-42-18t-18-42v-560q0-24 18-42t42-18h440q24 0 42 18t18 42v560q0 24-18 42t-42 18H300Zm0-60h440v-560H300v560ZM180-80q-24 0-42-18t-18-42v-590q0-12.75 8.68-21.38 8.67-8.62 21.5-8.62 12.82 0 21.32 8.62 8.5 8.63 8.5 21.38v590h470q12.75 0 21.38 8.68 8.62 8.67 8.62 21.5 0 12.82-8.62 21.32Q662.75-80 650-80H180Zm120-180v-560 560Z',
    content_paste: 'M180-120q-26 0-43-17t-17-43v-600q0-26 17-43t43-17h202q7-35 34.5-57.5T480-920q36 0 63.5 22.5T578-840h202q26 0 43 17t17 43v600q0 26-17 43t-43 17H180Zm0-60h600v-600h-60v60q0 12.75-8.62 21.37Q702.75-690 690-690H270q-12.75 0-21.37-8.63Q240-707.25 240-720v-60h-60v600Zm328.5-611.5Q520-803 520-820t-11.5-28.5Q497-860 480-860t-28.5 11.5Q440-837 440-820t11.5 28.5Q463-780 480-780t28.5-11.5Z',
    send: 'M814-452 162-178q-15 6-28.5-2.5T120-205v-550q0-16 13.5-24.5T162-782l652 274q18 8 18 28t-18 28ZM180-253l544-227-544-230v168l242 62-242 60v167Zm0 0v-457 457Z',
    folder_open: 'M140-160q-23 0-41.5-18.5T80-220v-520q0-23 18.5-41.5T140-800h256q12.44 0 23.72 5t19.37 13.09L481-740h369q12.75 0 21.38 8.68 8.62 8.67 8.62 21.5 0 12.82-8.62 21.32-8.63 8.5-21.38 8.5H455l-60-60H140v520l90-355q5-20 21.83-32.5Q268.65-620 289-620h574q29 0 47.5 23t10.5 52l-88 339q-6 24-22 35t-41 11H140Zm63-60h572l84-340H287l-84 340Zm-63-353v-167 167Zm63 353 84-340-84 340Z',
    refresh: 'M480-160q-133 0-226.5-93.5T160-480q0-133 93.5-226.5T480-800q85 0 149 34.5T740-671v-99q0-13 8.5-21.5T770-800q13 0 21.5 8.5T800-770v194q0 13-8.5 21.5T770-546H576q-13 0-21.5-8.5T546-576q0-13 8.5-21.5T576-606h138q-38-60-97-97t-137-37q-109 0-184.5 75.5T220-480q0 109 75.5 184.5T480-220q75 0 140-39.5T717-366q5-11 16.5-16.5t22.5-.5q12 5 16 16.5t-1 23.5q-39 84-117.5 133.5T480-160Z',
    close: 'M480-438 270-228q-9 9-21 9t-21-9q-9-9-9-21t9-21l210-210-210-210q-9-9-9-21t9-21q9-9 21-9t21 9l210 210 210-210q9-9 21-9t21 9q9 9 9 21t-9 21L522-480l210 210q9 9 9 21t-9 21q-9 9-21 9t-21-9L480-438Z',
    cancel: 'm480-438 129 129q9 9 21 9t21-9q9-9 9-21t-9-21L522-480l129-129q9-9 9-21t-9-21q-9-9-21-9t-21 9L480-522 351-651q-9-9-21-9t-21 9q-9 9-9 21t9 21l129 129-129 129q-9 9-9 21t9 21q9 9 21 9t21-9l129-129Zm0 358q-82 0-155-31.5t-127.5-86Q143-252 111.5-325T80-480q0-83 31.5-156t86-127Q252-817 325-848.5T480-880q83 0 156 31.5T763-763q54 54 85.5 127T880-480q0 82-31.5 155T763-197.5q-54 54.5-127 86T480-80Zm0-60q142 0 241-99.5T820-480q0-142-99-241t-241-99q-141 0-240.5 99T140-480q0 141 99.5 240.5T480-140Zm0-340Z',
    shield: 'M470.12-85q-4.56-1-9.12-3-139-47-220-168.5t-81-266.61V-719q0-19.26 10.88-34.66Q181.75-769.07 199-776l260-97q11-4 21-4t21 4l260 97q17.25 6.93 28.13 22.34Q800-738.26 800-719v195.89Q800-378 719-256.5T499-88q-4.56 2-9.12 3T480-84q-5.32 0-9.88-1Zm9.88-58q115-38 187.5-143.5T740-523v-196l-260-98-260 98v196q0 131 72.5 236.5T480-143Zm0-337Z',
    tune: 'M435.5-128.63Q427-137.25 427-150v-165q0-12.75 8.68-21.38 8.67-8.62 21.5-8.62 12.82 0 21.32 8.62 8.5 8.63 8.5 21.38v53h323q12.75 0 21.38 8.68 8.62 8.67 8.62 21.5 0 12.82-8.62 21.32-8.63 8.5-21.38 8.5H487v52q0 12.75-8.68 21.37-8.67 8.63-21.5 8.63-12.82 0-21.32-8.63ZM150-202q-12.75 0-21.37-8.68-8.63-8.67-8.63-21.5 0-12.82 8.63-21.32 8.62-8.5 21.37-8.5h187q12.75 0 21.38 8.68 8.62 8.67 8.62 21.5 0 12.82-8.62 21.32-8.63 8.5-21.38 8.5H150Zm165.5-174.63Q307-385.25 307-398v-52H150q-12.75 0-21.37-8.68-8.63-8.67-8.63-21.5 0-12.82 8.63-21.32 8.62-8.5 21.37-8.5h157v-54q0-12.75 8.68-21.38 8.67-8.62 21.5-8.62 12.82 0 21.32 8.62 8.5 8.63 8.5 21.38v166q0 12.75-8.68 21.37-8.67 8.63-21.5 8.63-12.82 0-21.32-8.63ZM457-450q-12.75 0-21.37-8.68-8.63-8.67-8.63-21.5 0-12.82 8.63-21.32 8.62-8.5 21.37-8.5h353q12.75 0 21.38 8.68 8.62 8.67 8.62 21.5 0 12.82-8.62 21.32-8.63 8.5-21.38 8.5H457Zm144.5-173.63Q593-632.25 593-645v-165q0-12.75 8.68-21.38 8.67-8.62 21.5-8.62 12.82 0 21.32 8.62 8.5 8.63 8.5 21.38v52h157q12.75 0 21.38 8.68 8.62 8.67 8.62 21.5 0 12.82-8.62 21.32-8.63 8.5-21.38 8.5H653v53q0 12.75-8.68 21.37-8.67 8.63-21.5 8.63-12.82 0-21.32-8.63ZM150-698q-12.75 0-21.37-8.68-8.63-8.67-8.63-21.5 0-12.82 8.63-21.32 8.62-8.5 21.37-8.5h353q12.75 0 21.38 8.68 8.62 8.67 8.62 21.5 0 12.82-8.62 21.32-8.63 8.5-21.38 8.5H150Z',
    history: 'M477-120q-142 0-243.5-95.5T121-451q-1-12 7.5-21t21.5-9q12 0 20.5 8.5T181-451q11 115 95 193t201 78q127 0 215-89t88-216q0-124-89-209.5T477-780q-68 0-127.5 31T246-667h75q13 0 21.5 8.5T351-637q0 13-8.5 21.5T321-607H172q-13 0-21.5-8.5T142-637v-148q0-13 8.5-21.5T172-815q13 0 21.5 8.5T202-785v76q52-61 123.5-96T477-840q75 0 141 28t115.5 76.5Q783-687 811.5-622T840-482q0 75-28.5 141t-78 115Q684-177 618-148.5T477-120Zm34-374 115 113q9 9 9 21.5t-9 21.5q-9 9-21 9t-21-9L460-460q-5-5-7-10.5t-2-11.5v-171q0-13 8.5-21.5T481-683q13 0 21.5 8.5T511-653v159Z',
    palette: 'M480-80q-82 0-155-31.5t-127.5-86Q143-252 111.5-325T80-480q0-85 32-158t87.5-127q55.5-54 130-84.5T489-880q79 0 150 26.5T763.5-780q53.5 47 85 111.5T880-527q0 108-63 170.5T650-294h-75q-18 0-31 14t-13 31q0 27 14.5 46t14.5 44q0 38-21 58.5T480-80Zm0-400Zm-198 11q15-15 15-35t-15-35q-15-15-35-15t-35 15q-15 15-15 35t15 35q15 15 35 15t35-15Zm126-170q15-15 15-35t-15-35q-15-15-35-15t-35 15q-15 15-15 35t15 35q15 15 35 15t35-15Zm214 0q15-15 15-35t-15-35q-15-15-35-15t-35 15q-15 15-15 35t15 35q15 15 35 15t35-15Zm131 170q15-15 15-35t-15-35q-15-15-35-15t-35 15q-15 15-15 35t15 35q15 15 35 15t35-15ZM480-140q11 0 15.5-4.5T500-159q0-14-14.5-26T471-238q0-46 30-81t76-35h73q76 0 123-44.5T820-527q0-132-100-212.5T489-820q-146 0-247.5 98.5T140-480q0 141 99.5 240.5T480-140Z',
    sync: 'M220-477q0 63 23.5 109.5T307-287l30 21v-94q0-13 8.5-21.5T367-390q13 0 21.5 8.5T397-360v170q0 13-8.5 21.5T367-160H197q-13 0-21.5-8.5T167-190q0-13 8.5-21.5T197-220h100l-15-12q-64-51-93-111t-29-134q0-94 49.5-171.5T342-766q11-5 21 0t14 16q5 11 0 22.5T361-710q-64 34-102.5 96.5T220-477Zm520-6q0-48-23.5-97.5T655-668l-29-26v94q0 13-8.5 21.5T596-570q-13 0-21.5-8.5T566-600v-170q0-13 8.5-21.5T596-800h170q13 0 21.5 8.5T796-770q0 13-8.5 21.5T766-740H665l15 14q60 56 90 120t30 123q0 93-48 169.5T623-195q-11 6-22.5 1.5T584-210q-5-11 0-22.5t16-17.5q65-33 102.5-96T740-483Z',
    check_circle: 'm421-389-98-98q-9-9-22-9t-23 10q-9 9-9 22t9 22l122 123q9 9 21 9t21-9l239-239q10-10 10-23t-10-23q-10-9-23.5-8.5T635-603L421-389Zm59 309q-82 0-155-31.5t-127.5-86Q143-252 111.5-325T80-480q0-83 31.5-156t86-127Q252-817 325-848.5T480-880q83 0 156 31.5T763-763q54 54 85.5 127T880-480q0 82-31.5 155T763-197.5q-54 54.5-127 86T480-80Zm0-60q142 0 241-99.5T820-480q0-142-99-241t-241-99q-141 0-240.5 99T140-480q0 141 99.5 240.5T480-140Zm0-340Z',
    error: 'M503.5-289.48q9.5-9.48 9.5-23.5t-9.48-23.52q-9.48-9.5-23.5-9.5t-23.52 9.48q-9.5 9.48-9.5 23.5t9.48 23.52q9.48 9.5 23.5 9.5t23.52-9.48Zm1-152.15q8.5-8.62 8.5-21.37v-193q0-12.75-8.68-21.38-8.67-8.62-21.5-8.62-12.82 0-21.32 8.62-8.5 8.63-8.5 21.38v193q0 12.75 8.68 21.37 8.67 8.63 21.5 8.63 12.82 0 21.32-8.63ZM480.27-80q-82.74 0-155.5-31.5Q252-143 197.5-197.5t-86-127.34Q80-397.68 80-480.5t31.5-155.66Q143-709 197.5-763t127.34-85.5Q397.68-880 480.5-880t155.66 31.5Q709-817 763-763t85.5 127Q880-563 880-480.27q0 82.74-31.5 155.5Q817-252 763-197.68q-54 54.31-127 86Q563-80 480.27-80Zm.23-60Q622-140 721-239.5t99-241Q820-622 721.19-721T480-820q-141 0-240.5 98.81T140-480q0 141 99.5 240.5t241 99.5Zm-.5-340Z',
    warning: 'M92-120q-9 0-15.5-4T66-135q-4-7-4.5-14.5T66-165l388-670q5-8 11.5-11.5T480-850q8 0 14.5 3.5T506-835l388 670q5 8 4.5 15.5T894-135q-4 7-10.5 11t-15.5 4H92Zm52-60h672L480-760 144-180Zm361.5-65.5Q514-254 514-267t-8.5-21.5Q497-297 484-297t-21.5 8.5Q454-280 454-267t8.5 21.5Q471-237 484-237t21.5-8.5Zm0-111Q514-365 514-378v-164q0-13-8.5-21.5T484-572q-13 0-21.5 8.5T454-542v164q0 13 8.5 21.5T484-348q13 0 21.5-8.5ZM480-470Z',
    delete: 'M261-120q-24.75 0-42.37-17.63Q201-155.25 201-180v-570h-11q-12.75 0-21.37-8.68-8.63-8.67-8.63-21.5 0-12.82 8.63-21.32 8.62-8.5 21.37-8.5h158q0-13 8.63-21.5 8.62-8.5 21.37-8.5h204q12.75 0 21.38 8.62Q612-822.75 612-810h158q12.75 0 21.38 8.68 8.62 8.67 8.62 21.5 0 12.82-8.62 21.32-8.63 8.5-21.38 8.5h-11v570q0 24.75-17.62 42.37Q723.75-120 699-120H261Zm438-630H261v570h438v-570ZM418.5-274.63q8.5-8.62 8.5-21.37v-339q0-12.75-8.68-21.38-8.67-8.62-21.5-8.62-12.82 0-21.32 8.62-8.5 8.63-8.5 21.38v339q0 12.75 8.68 21.37 8.67 8.63 21.5 8.63 12.82 0 21.32-8.63Zm166 0q8.5-8.62 8.5-21.37v-339q0-12.75-8.68-21.38-8.67-8.62-21.5-8.62-12.82 0-21.32 8.62-8.5 8.63-8.5 21.38v339q0 12.75 8.68 21.37 8.67 8.63 21.5 8.63 12.82 0 21.32-8.63ZM261-750v570-570Z',
    add: 'M450-450H230q-12.75 0-21.37-8.68-8.63-8.67-8.63-21.5 0-12.82 8.63-21.32 8.62-8.5 21.37-8.5h220v-220q0-12.75 8.68-21.38 8.67-8.62 21.5-8.62 12.82 0 21.32 8.62 8.5 8.63 8.5 21.38v220h220q12.75 0 21.38 8.68 8.62 8.67 8.62 21.5 0 12.82-8.62 21.32-8.63 8.5-21.38 8.5H510v220q0 12.75-8.68 21.37-8.67 8.63-21.5 8.63-12.82 0-21.32-8.63-8.5-8.62-8.5-21.37v-220Z',
    info: 'M504.5-288.63q8.5-8.62 8.5-21.37v-180q0-12.75-8.68-21.38-8.67-8.62-21.5-8.62-12.82 0-21.32 8.62-8.5 8.63-8.5 21.38v180q0 12.75 8.68 21.37 8.67 8.63 21.5 8.63 12.82 0 21.32-8.63Zm-1-314.57q9.5-9.2 9.5-22.8 0-14.45-9.48-24.22-9.48-9.78-23.5-9.78t-23.52 9.78Q447-640.45 447-626q0 13.6 9.48 22.8 9.48 9.2 23.5 9.2t23.52-9.2ZM480.27-80q-82.74 0-155.5-31.5Q252-143 197.5-197.5t-86-127.34Q80-397.68 80-480.5t31.5-155.66Q143-709 197.5-763t127.34-85.5Q397.68-880 480.5-880t155.66 31.5Q709-817 763-763t85.5 127Q880-563 880-480.27q0 82.74-31.5 155.5Q817-252 763-197.68q-54 54.31-127 86Q563-80 480.27-80Zm.23-60Q622-140 721-239.5t99-241Q820-622 721.19-721T480-820q-141 0-240.5 98.81T140-480q0 141 99.5 240.5t241 99.5Zm-.5-340Z',
  };

  const I18N = {
    zh: {
      appTitle: '反代一切 · RPA',
      appSub: '内嵌式网页 AI 中继插件',
      fabIdle: 'RPA',
      fabWaiting: 'RPA 待回复',
      tabRelay: '中继台',
      tabProfiles: '配置',
      tabSessions: '记录',
      tabSettings: '外观',
      noActiveTitle: '当前没有等待回复的轮次',
      noActiveDesc: '在 DSH 对话框选择「反代一切-仅文本 / 多文件 / ZIP打包」发起任务，待发送提示词会自动出现在这里。',
      statusWaiting: '等待粘贴回复',
      statusExport: '待确认导出',
      statusRepair: '格式待修正',
      statusArtifacts: '等待产物文件',
      statusReady: '已校验就绪',
      newWebChat: '新网页对话 (Full)',
      cancelWait: '取消等待',
      exportGateTitle: '外发文件确认',
      exportGateDesc: '以下文件将提供给网页端模型（敏感路径与密钥已自动拦截）：',
      approveExport: '确认导出并显示提示词',
      step1Title: '1. 复制并发送到网页端 AI',
      copyPrompt: '复制提示词',
      reqDir: '请求目录',
      artDir: '产物目录',
      expand: '展开全文',
      collapse: '收起',
      step2Title: '2. 粘贴网页端回复并校验',
      replyPlaceholder: '将网页端 AI 的回复全文粘贴到此处（支持 ```json 操作块或直接自然语言结论）…',
      readClipboard: '读取剪贴板',
      submitReply: '校验并提交 (Ctrl+Enter)',
      repairTitle: '格式校验未通过（尚未执行）',
      fixTagSubmit: '更新为本轮 tag 并提交',
      copyRetry: '复制纠错提示词',
      artifactsTitle: '等待产物文件',
      rescan: '重新扫描',
      profilesTitle: '网页 AI 模型配置',
      useProfile: '用于当前会话',
      addProfile: '保存配置',
      profileId: '配置 ID',
      profileName: '显示名称',
      inputMode: '输入模式',
      maxFiles: '最大附件数',
      sessionsTitle: '持久化会话',
      auditTitle: '最近审计日志',
      noSessions: '暂无历史会话',
      noAudit: '暂无审计记录',
      themeTitle: '主题与色彩',
      themeMode: '明暗模式',
      themeSystem: '跟随系统',
      themeLight: '浅色',
      themeDark: '深色',
      seedColor: 'Material 3 主题色',
      language: '界面语言',
      aboutTitle: '关于插件',
      aboutDesc: 'Reverse Proxy All (RPA) · 纯内嵌 C++17 Node-API 引擎，Apache-2.0 开源协议。零独立浏览器进程、本地权限与外发边界严格隔离。',
      copied: '已复制到剪贴板',
      copyFailed: '复制失败',
      submitted: '校验通过，已回传 DSH 继续执行',
      cancelled: '已取消当前轮次等待',
      switchedMode: '已切换同步模式',
      switchedNewChat: '已切换新网页对话（Full 模式）',
      profileSaved: '模型配置已保存',
      profileDeleted: '已删除配置',
      profileSwitched: '已切换当前会话配置',
      exportApproved: '已确认导出',
      rescanDone: '产物目录已重新扫描',
      clipboardRead: '已从剪贴板填入，请确认后提交',
      chars: '字符',
    },
    en: {
      appTitle: 'Reverse Proxy All · RPA',
      appSub: 'Embedded Web AI Relay Plugin',
      fabIdle: 'RPA',
      fabWaiting: 'RPA Waiting',
      tabRelay: 'Relay',
      tabProfiles: 'Profiles',
      tabSessions: 'History',
      tabSettings: 'Look',
      noActiveTitle: 'No active turn waiting for reply',
      noActiveDesc: 'Select rpa / rpa-text (反代一切-仅文本) in DSH and send a prompt; generated relay prompts will appear here automatically.',
      statusWaiting: 'Waiting Reply',
      statusExport: 'Confirm Export',
      statusRepair: 'Needs Repair',
      statusArtifacts: 'Waiting Artifacts',
      statusReady: 'Ready',
      newWebChat: 'New Web Chat (Full)',
      cancelWait: 'Cancel Wait',
      exportGateTitle: 'Outbound Export Confirmation',
      exportGateDesc: 'Review files queued for external web AI (sensitive paths & secrets are automatically blocked):',
      approveExport: 'Approve Export',
      step1Title: '1. Copy & Send to Web AI',
      copyPrompt: 'Copy Prompt',
      reqDir: 'Request Dir',
      artDir: 'Artifacts Dir',
      expand: 'Expand',
      collapse: 'Collapse',
      step2Title: '2. Paste Web AI Reply & Validate',
      replyPlaceholder: 'Paste the full reply from your web AI chat here (```json action block or plain text answer)…',
      readClipboard: 'Read Clipboard',
      submitReply: 'Validate & Submit (Ctrl+Enter)',
      repairTitle: 'Validation Failed (Not Executed)',
      fixTagSubmit: 'Fix Tag to Current Turn & Submit',
      copyRetry: 'Copy Retry Prompt',
      artifactsTitle: 'Waiting for Declared Artifacts',
      rescan: 'Rescan',
      profilesTitle: 'Web AI Profiles',
      useProfile: 'Use in Session',
      addProfile: 'Save Profile',
      profileId: 'Profile ID',
      profileName: 'Display Name',
      inputMode: 'Input Mode',
      maxFiles: 'Max Files',
      sessionsTitle: 'Persisted Sessions',
      auditTitle: 'Recent Audit Logs',
      noSessions: 'No sessions recorded yet',
      noAudit: 'No audit entries yet',
      themeTitle: 'Theme & Appearance',
      themeMode: 'Color Scheme',
      themeSystem: 'System',
      themeLight: 'Light',
      themeDark: 'Dark',
      seedColor: 'Material 3 Seed Color',
      language: 'Language',
      aboutTitle: 'About Plugin',
      aboutDesc: 'Reverse Proxy All (RPA) · Embedded C++17 Node-API engine, Apache-2.0. Zero standalone browser process; strict local/export security boundary.',
      copied: 'Copied to clipboard',
      copyFailed: 'Copy failed',
      submitted: 'Validated and handed back to DSH',
      cancelled: 'Turn wait cancelled',
      switchedMode: 'Sync mode updated',
      switchedNewChat: 'Switched to new web chat (Full)',
      profileSaved: 'Profile saved',
      profileDeleted: 'Profile deleted',
      profileSwitched: 'Session profile updated',
      exportApproved: 'Export approved',
      rescanDone: 'Artifacts rescanned',
      clipboardRead: 'Loaded clipboard text; review before submitting',
      chars: 'chars',
    },
  };

  const SEED_PRESETS = ['#3f51b5', '#673ab7', '#1976d2', '#00796b', '#2e7d32', '#c77700'];

  const state = {
    open: false,
    tab: 'relay',
    dashboard: null,
    selectedTurnId: '',
    lastAutoOpenedTurnId: '',
    promptExpanded: false,
    drafts: Object.create(null),
    lastValidationErr: null,
    lang: 'zh',
    themeMode: 'system',
    themeSeed: '#3f51b5',
    submitting: false,
    auditLogs: [],
  };

  function t(key) {
    const table = I18N[state.lang] || I18N.zh;
    return table[key] || I18N.zh[key] || key;
  }

  function esc(v) {
    return String(v == null ? '' : v)
      .replace(/&/g, '&amp;')
      .replace(/</g, '&lt;')
      .replace(/>/g, '&gt;')
      .replace(/"/g, '&quot;')
      .replace(/'/g, '&#39;');
  }

  function icon(name, size) {
    const px = size || 17;
    const d = ICON_PATHS[name] || ICON_PATHS.info;
    return '<svg class="rpa-icon" viewBox="0 -960 960 960" width="' + px + '" height="' + px + '" fill="currentColor" aria-hidden="true"><path d="' + d + '"/></svg>';
  }

  // ── Material 3 Tonal Color Derivation from Hex Seed ────────────────────
  function hexToHsl(hex) {
    let c = String(hex || '#3f51b5').replace('#', '');
    if (c.length === 3) c = c[0] + c[0] + c[1] + c[1] + c[2] + c[2];
    const n = parseInt(c, 16);
    if (Number.isNaN(n)) return { h: 231, s: 48, l: 48 };
    const r = ((n >> 16) & 255) / 255;
    const g = ((n >> 8) & 255) / 255;
    const b = (n & 255) / 255;
    const max = Math.max(r, g, b);
    const min = Math.min(r, g, b);
    const l = (max + min) / 2;
    let h = 0;
    let s = 0;
    if (max !== min) {
      const d = max - min;
      s = l > 0.5 ? d / (2 - max - min) : d / (max + min);
      if (max === r) h = ((g - b) / d + (g < b ? 6 : 0)) / 6;
      else if (max === g) h = ((b - r) / d + 2) / 6;
      else h = ((r - g) / d + 4) / 6;
    }
    return { h: Math.round(h * 360), s: Math.round(s * 100), l: Math.round(l * 100) };
  }

  function applyTheme(hostEl) {
    const prefersDark = window.matchMedia && window.matchMedia('(prefers-color-scheme: dark)').matches;
    const isDark = state.themeMode === 'dark' || (state.themeMode === 'system' && prefersDark);
    hostEl.setAttribute('data-theme', isDark ? 'dark' : 'light');

    const { h, s } = hexToHsl(state.themeSeed);
    const sat = Math.max(28, Math.min(82, s));
    if (isDark) {
      hostEl.style.setProperty('--md-primary', `hsl(${h} ${sat}% 74%)`);
      hostEl.style.setProperty('--md-on-primary', `hsl(${h} ${sat}% 16%)`);
      hostEl.style.setProperty('--md-primary-container', `hsl(${h} ${Math.max(24, sat - 12)}% 27%)`);
      hostEl.style.setProperty('--md-on-primary-container', `hsl(${h} ${Math.min(92, sat + 10)}% 90%)`);
    } else {
      hostEl.style.setProperty('--md-primary', `hsl(${h} ${sat}% 44%)`);
      hostEl.style.setProperty('--md-on-primary', '#ffffff');
      hostEl.style.setProperty('--md-primary-container', `hsl(${h} ${Math.min(95, sat + 12)}% 91%)`);
      hostEl.style.setProperty('--md-on-primary-container', `hsl(${h} ${sat}% 20%)`);
    }
  }

  // ── RPC Client ─────────────────────────────────────────────────────────
  async function rpc(method, apiPath, body) {
    const resp = await fetch('/dsh-rpa/rpc', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ method, path: apiPath, body }),
    });
    const text = await resp.text();
    let data = {};
    try { data = JSON.parse(text); } catch { data = { raw: text }; }
    return { status: resp.status, ok: resp.ok, data };
  }

  async function fetchDashboard() {
    const resp = await fetch('/dsh-rpa/dashboard.json', { cache: 'no-store' });
    if (!resp.ok) return null;
    return resp.json();
  }

  async function copyText(text) {
    try {
      if (navigator.clipboard && navigator.clipboard.writeText) {
        await navigator.clipboard.writeText(text);
        showToast(t('copied'));
        return true;
      }
    } catch {
      // Fallback to native Win32 clipboard via C++ addon
    }
    const r = await rpc('POST', '/api/v1/clipboard/copy', { text });
    if (r.ok && r.data && r.data.ok) {
      showToast(t('copied'));
      return true;
    }
    showToast(t('copyFailed'));
    return false;
  }

  // ── Mount Shadow DOM ───────────────────────────────────────────────────
  const host = document.createElement('div');
  host.id = 'rpa-dsh-host';
  const shadow = host.attachShadow({ mode: 'open' });

  const link = document.createElement('link');
  link.rel = 'stylesheet';
  link.href = '/dsh-rpa/widget.css';
  shadow.appendChild(link);

  const root = document.createElement('div');
  root.innerHTML =
    '<button class="rpa-fab" id="rpa-fab" type="button"></button>' +
    '<div class="rpa-backdrop" id="rpa-backdrop"></div>' +
    '<aside class="rpa-drawer" id="rpa-drawer" role="dialog" aria-label="Reverse Proxy All">' +
      '<div class="rpa-header">' +
        '<div class="rpa-brand">' +
          '<div class="rpa-brand-mark">' + icon('swap_horiz', 18) + '</div>' +
          '<div><div class="rpa-brand-title" id="rpa-title"></div><div class="rpa-brand-sub" id="rpa-sub"></div></div>' +
        '</div>' +
        '<div class="rpa-header-actions">' +
          '<button class="rpa-icon-btn" id="rpa-refresh-btn" type="button" title="Refresh">' + icon('refresh', 18) + '</button>' +
          '<button class="rpa-icon-btn" id="rpa-close-btn" type="button" title="Close">' + icon('close', 18) + '</button>' +
        '</div>' +
      '</div>' +
      '<nav class="rpa-tabs" id="rpa-tabs"></nav>' +
      '<div class="rpa-body" id="rpa-body"></div>' +
    '</aside>' +
    '<div class="rpa-toast" id="rpa-toast"></div>';
  shadow.appendChild(root);

  function mountHost() {
    if (!document.body) {
      window.addEventListener('DOMContentLoaded', mountHost, { once: true });
      return;
    }
    if (!document.getElementById('rpa-dsh-host')) {
      document.body.appendChild(host);
    }
  }
  mountHost();

  const $ = (id) => shadow.getElementById(id);
  let toastTimer = null;
  function showToast(msg) {
    const el = $('rpa-toast');
    if (!el) return;
    el.textContent = msg;
    el.classList.add('show');
    clearTimeout(toastTimer);
    toastTimer = setTimeout(() => el.classList.remove('show'), 2200);
  }

  function getActiveTurns() {
    const raw = (state.dashboard && Array.isArray(state.dashboard.active_turns)) ? state.dashboard.active_turns : [];
    const humanWaiting = new Set(['WAITING_USER_REPLY', 'EXPORT_READY', 'NEED_REPAIR', 'WAITING_ARTIFACTS', 'NEED_APPROVAL']);
    // Only surface turns that genuinely need human attention (skip already-dispatched HOST_EXECUTING/READY noise).
    return raw.filter((x) => humanWaiting.has(x.status));
  }

  function getSelectedTurn() {
    const list = getActiveTurns();
    if (list.length === 0) return null;
    const hit = list.find((x) => x.turn_id === state.selectedTurnId);
    if (hit) return hit;
    state.selectedTurnId = list[0].turn_id;
    return list[0];
  }

  function statusBadge(status) {
    if (status === 'EXPORT_READY') return '<span class="rpa-chip rpa-chip-warn">' + esc(t('statusExport')) + '</span>';
    if (status === 'NEED_REPAIR') return '<span class="rpa-chip rpa-chip-err">' + esc(t('statusRepair')) + '</span>';
    if (status === 'WAITING_ARTIFACTS') return '<span class="rpa-chip rpa-chip-warn">' + esc(t('statusArtifacts')) + '</span>';
    if (status === 'READY') return '<span class="rpa-chip rpa-chip-ok">' + esc(t('statusReady')) + '</span>';
    return '<span class="rpa-chip rpa-chip-primary">' + esc(t('statusWaiting')) + '</span>';
  }

  function renderFab() {
    const fab = $('rpa-fab');
    const active = getActiveTurns();
    if (active.length > 0) {
      fab.classList.add('has-active');
      fab.innerHTML =
        '<span class="rpa-fab-pulse"></span>' +
        icon('swap_horiz', 18) +
        '<span>' + esc(t('fabWaiting')) + '</span>' +
        '<span class="rpa-fab-badge">' + active.length + '</span>';
    } else {
      fab.classList.remove('has-active');
      fab.innerHTML = icon('swap_horiz', 18) + '<span>' + esc(t('fabIdle')) + '</span>';
    }
  }

  function renderHeaderAndTabs() {
    $('rpa-title').textContent = t('appTitle');
    $('rpa-sub').textContent = t('appSub');
    const tabs = [
      { id: 'relay', icon: 'swap_horiz', label: t('tabRelay') },
      { id: 'profiles', icon: 'tune', label: t('tabProfiles') },
      { id: 'sessions', icon: 'history', label: t('tabSessions') },
      { id: 'settings', icon: 'palette', label: t('tabSettings') },
    ];
    $('rpa-tabs').innerHTML = tabs.map((tb) =>
      '<button class="rpa-tab' + (state.tab === tb.id ? ' active' : '') + '" data-tab="' + tb.id + '" type="button">' +
        icon(tb.icon, 16) + '<span>' + esc(tb.label) + '</span></button>'
    ).join('');
  }

  function renderRelayTab() {
    const active = getActiveTurns();
    const turn = getSelectedTurn();
    if (!turn) {
      return (
        '<div class="rpa-card rpa-empty">' +
          icon('swap_horiz', 34) +
          '<div style="font-weight:700;color:var(--md-on-surface)">' + esc(t('noActiveTitle')) + '</div>' +
          '<div class="rpa-muted">' + esc(t('noActiveDesc')) + '</div>' +
        '</div>'
      );
    }

    const tag = `${turn.session_id}/${turn.turn_number}/${turn.request_nonce}`;
    const promptText = turn.prompt_text || '';
    const draft = state.drafts[turn.turn_id] || '';
    const warnings = Array.isArray(turn.warnings) ? turn.warnings : [];
    const uploads = Array.isArray(turn.upload_files) ? turn.upload_files : [];
    const mode = turn.sync_mode || 'delta';
    const html = [];

    // Multi-turn switcher if >1 active turn
    if (active.length > 1) {
      html.push('<div class="rpa-row">' + active.map((at) =>
        '<button class="rpa-btn rpa-btn-sm ' + (at.turn_id === turn.turn_id ? 'rpa-btn-tonal' : '') +
        '" data-select-turn="' + esc(at.turn_id) + '" type="button">#' + at.turn_number + ' · ' + esc(at.session_id) + '</button>'
      ).join('') + '</div>');
    }

    // Turn Status & Context Sync Bar
    html.push(
      '<div class="rpa-card">' +
        '<div class="rpa-row-between">' +
          '<div class="rpa-row">' + statusBadge(turn.status) + '<span class="rpa-chip rpa-mono">' + esc(tag) + '</span></div>' +
          '<span class="rpa-chip">' + esc(mode.toUpperCase()) + '</span>' +
        '</div>' +
        '<div class="rpa-row-between">' +
          '<div class="rpa-seg">' +
            ['delta', 'full', 'checkpoint'].map((m) =>
              '<button type="button" data-sync-mode="' + m + '" class="' + (mode === m ? 'active' : '') + '">' + m.toUpperCase() + '</button>'
            ).join('') +
          '</div>' +
          '<div class="rpa-row">' +
            '<button class="rpa-btn rpa-btn-sm" data-act="new-chat" type="button">' + icon('sync', 14) + '<span>' + esc(t('newWebChat')) + '</span></button>' +
            '<button class="rpa-btn rpa-btn-sm rpa-btn-danger" data-act="cancel-turn" type="button">' + icon('cancel', 14) + '<span>' + esc(t('cancelWait')) + '</span></button>' +
          '</div>' +
        '</div>' +
      '</div>'
    );

    // Export Confirmation Gate
    if (turn.status === 'EXPORT_READY') {
      const files = (turn.manifest && Array.isArray(turn.manifest.files)) ? turn.manifest.files : [];
      html.push(
        '<div class="rpa-card rpa-card-warn">' +
          '<div class="rpa-section-title">' + icon('shield', 16) + '<span>' + esc(t('exportGateTitle')) + '</span></div>' +
          '<div style="font-size:12px">' + esc(t('exportGateDesc')) + '</div>' +
          (files.length > 0 ? '<div class="rpa-list">' + files.map((f) =>
            '<div class="rpa-list-item"><span class="rpa-mono">' + esc(f.relative_path) + '</span><span class="rpa-muted">' + esc(f.transport) + ' · ' + esc(f.size_bytes) + ' B</span></div>'
          ).join('') + '</div>' : '') +
          '<div><button class="rpa-btn rpa-btn-primary" data-act="approve-export" type="button">' + icon('check_circle', 16) + '<span>' + esc(t('approveExport')) + '</span></button></div>' +
        '</div>'
      );
    }

    // Step 1: Copy Prompt Card
    if (turn.status !== 'EXPORT_READY') {
      html.push(
        '<div class="rpa-card">' +
          '<div class="rpa-row-between">' +
            '<div class="rpa-section-title">' + icon('content_copy', 16) + '<span>' + esc(t('step1Title')) + '</span></div>' +
            '<span class="rpa-muted">' + promptText.length + ' ' + esc(t('chars')) + '</span>' +
          '</div>' +
          '<div class="rpa-row">' +
            '<button class="rpa-btn rpa-btn-primary" data-act="copy-prompt" type="button">' + icon('content_copy', 16) + '<span>' + esc(t('copyPrompt')) + '</span></button>' +
            '<button class="rpa-btn rpa-btn-sm" data-act="open-req-dir" type="button">' + icon('folder_open', 15) + '<span>' + esc(t('reqDir')) + '</span></button>' +
            '<button class="rpa-btn rpa-btn-sm" data-act="open-art-dir" type="button">' + icon('folder_open', 15) + '<span>' + esc(t('artDir')) + '</span></button>' +
            '<button class="rpa-btn rpa-btn-sm" data-act="toggle-expand" type="button">' + esc(state.promptExpanded ? t('collapse') : t('expand')) + '</button>' +
          '</div>' +
          '<pre class="rpa-pre' + (state.promptExpanded ? ' expanded' : '') + '">' + esc(promptText) + '</pre>' +
          (uploads.length > 0 ? '<div class="rpa-muted">' + uploads.map((u) => '<div>• ' + esc(u) + '</div>').join('') + '</div>' : '') +
          (warnings.length > 0 ? '<div class="rpa-card rpa-card-warn" style="padding:8px 10px;font-size:11.5px">' + warnings.map((w) => '<div>' + esc(w) + '</div>').join('') + '</div>' : '') +
        '</div>'
      );
    }

    // Validation Error & Retry Prompt Card
    if (turn.status === 'NEED_REPAIR' || (state.lastValidationErr && state.lastValidationErr.turnId === turn.turn_id)) {
      const errCode = turn.error_code || (state.lastValidationErr && state.lastValidationErr.code) || 'VALIDATION_ERROR';
      const errMsg = turn.error_message || (state.lastValidationErr && state.lastValidationErr.msg) || '';
      const retryPrompt = turn.retry_prompt || (state.lastValidationErr && state.lastValidationErr.retryPrompt) || '';
      const isTagMismatch = (errCode === 'TURN_MISMATCH' || errCode === 'NONCE_MISMATCH' || errCode === 'INVALID_TAG');
      html.push(
        '<div class="rpa-card rpa-card-error">' +
          '<div class="rpa-section-title" style="color:inherit">' + icon('error', 16) + '<span>' + esc(t('repairTitle')) + ' [' + esc(errCode) + ']</span></div>' +
          '<div style="font-size:12px">' + esc(errMsg) + '</div>' +
          '<div class="rpa-row">' +
            (isTagMismatch ? '<button class="rpa-btn rpa-btn-sm rpa-btn-primary" data-act="fix-tag-submit" type="button">' + icon('check_circle', 14) + '<span>' + esc(t('fixTagSubmit')) + '</span></button>' : '') +
            (retryPrompt ? '<button class="rpa-btn rpa-btn-sm" data-act="copy-retry" type="button">' + icon('content_copy', 14) + '<span>' + esc(t('copyRetry')) + '</span></button>' : '') +
          '</div>' +
        '</div>'
      );
    }

    // Waiting Artifacts Card
    if (turn.status === 'WAITING_ARTIFACTS') {
      const missing = (turn.artifacts && Array.isArray(turn.artifacts.missing_artifacts)) ? turn.artifacts.missing_artifacts : [];
      html.push(
        '<div class="rpa-card rpa-card-warn">' +
          '<div class="rpa-section-title" style="color:inherit">' + icon('warning', 16) + '<span>' + esc(t('artifactsTitle')) + '</span></div>' +
          (missing.length > 0 ? '<div class="rpa-mono">' + missing.map((m) => '<div>• ' + esc(m) + '</div>').join('') + '</div>' : '') +
          '<div class="rpa-row">' +
            '<button class="rpa-btn rpa-btn-sm rpa-btn-primary" data-act="rescan" type="button">' + icon('refresh', 14) + '<span>' + esc(t('rescan')) + '</span></button>' +
            '<button class="rpa-btn rpa-btn-sm" data-act="open-art-dir" type="button">' + icon('folder_open', 14) + '<span>' + esc(t('artDir')) + '</span></button>' +
          '</div>' +
        '</div>'
      );
    }

    // Step 2: Paste Reply & Validate Card
    html.push(
      '<div class="rpa-card">' +
        '<div class="rpa-section-title">' + icon('content_paste', 16) + '<span>' + esc(t('step2Title')) + '</span></div>' +
        '<textarea class="rpa-textarea" id="rpa-reply-input" placeholder="' + esc(t('replyPlaceholder')) + '">' + esc(draft) + '</textarea>' +
        '<div class="rpa-row-between">' +
          '<button class="rpa-btn rpa-btn-sm" data-act="read-clip" type="button">' + icon('content_paste', 15) + '<span>' + esc(t('readClipboard')) + '</span></button>' +
          '<button class="rpa-btn rpa-btn-primary" data-act="submit-reply" type="button"' + (state.submitting ? ' disabled' : '') + '>' + icon('send', 15) + '<span>' + esc(t('submitReply')) + '</span></button>' +
        '</div>' +
      '</div>'
    );

    return html.join('');
  }

  function renderProfilesTab() {
    const profiles = (state.dashboard && Array.isArray(state.dashboard.profiles)) ? state.dashboard.profiles : [];
    const activeTurn = getSelectedTurn();
    const builtInIds = new Set(['rpa-text', 'rpa-files', 'rpa-zip']);
    const listHtml = profiles.map((p) => {
      const inp = (p && p.input) || {};
      const mode = inp.mode || p.input_mode || 'plain_text';
      const maxFiles = inp.max_files != null ? inp.max_files : (p.max_files != null ? p.max_files : 5);
      const supImg = inp.supports_images != null ? inp.supports_images : Boolean(p.supports_images);
      const supZip = inp.supports_zip != null ? inp.supports_zip : Boolean(p.supports_zip);
      return (
        '<div class="rpa-list-item">' +
          '<div class="rpa-row-between">' +
            '<div><strong>' + esc(p.display_name) + '</strong> <span class="rpa-mono rpa-muted">(' + esc(p.id) + ')</span></div>' +
            '<span class="rpa-chip">' + esc(mode) + '</span>' +
          '</div>' +
          '<div class="rpa-muted">max_files=' + esc(maxFiles) + ' · images=' + esc(supImg) + ' · zip=' + esc(supZip) + '</div>' +
          '<div class="rpa-row">' +
            (activeTurn ? '<button class="rpa-btn rpa-btn-sm rpa-btn-tonal" data-use-profile="' + esc(p.id) + '" type="button">' + esc(t('useProfile')) + '</button>' : '') +
            (!builtInIds.has(p.id) ? '<button class="rpa-btn rpa-btn-sm rpa-btn-danger" data-del-profile="' + esc(p.id) + '" type="button">' + icon('delete', 14) + '</button>' : '') +
          '</div>' +
        '</div>'
      );
    }).join('');

    return (
      '<div class="rpa-card">' +
        '<div class="rpa-section-title">' + icon('tune', 16) + '<span>' + esc(t('profilesTitle')) + '</span></div>' +
        '<div class="rpa-list">' + listHtml + '</div>' +
      '</div>' +
      '<div class="rpa-card">' +
        '<div class="rpa-section-title">' + icon('add', 16) + '<span>' + esc(t('addProfile')) + '</span></div>' +
        '<div class="rpa-row">' +
          '<div class="rpa-field"><label>' + esc(t('profileId')) + '</label><input class="rpa-input" id="rpa-prof-id" placeholder="my-web-model" /></div>' +
          '<div class="rpa-field"><label>' + esc(t('profileName')) + '</label><input class="rpa-input" id="rpa-prof-name" placeholder="My Web AI" /></div>' +
        '</div>' +
        '<div class="rpa-row">' +
          '<div class="rpa-field"><label>' + esc(t('inputMode')) + '</label>' +
            '<select class="rpa-select" id="rpa-prof-mode">' +
              '<option value="plain_text">plain_text</option>' +
              '<option value="limited_files">limited_files</option>' +
              '<option value="zip_store">zip_store</option>' +
            '</select>' +
          '</div>' +
          '<div class="rpa-field"><label>' + esc(t('maxFiles')) + '</label><input class="rpa-input" id="rpa-prof-maxfiles" type="number" min="1" max="50" value="5" /></div>' +
        '</div>' +
        '<div><button class="rpa-btn rpa-btn-primary" data-act="save-profile" type="button">' + icon('add', 15) + '<span>' + esc(t('addProfile')) + '</span></button></div>' +
      '</div>'
    );
  }

  function renderSessionsTab() {
    const sessions = (state.dashboard && Array.isArray(state.dashboard.sessions)) ? state.dashboard.sessions : [];
    const sessHtml = sessions.length === 0
      ? '<div class="rpa-muted">' + esc(t('noSessions')) + '</div>'
      : sessions.slice(0, 20).map((s) =>
          '<div class="rpa-list-item">' +
            '<div class="rpa-row-between"><span class="rpa-mono" style="font-weight:700">' + esc(s.session_id) + '</span><span class="rpa-chip">' + esc(s.host_type) + ' · #' + esc(s.current_turn) + '</span></div>' +
            '<div class="rpa-muted">' + esc(s.profile_id) + ' · ' + esc(s.context_mode) + ' · ' + esc(s.updated_at || '') + '</div>' +
          '</div>'
        ).join('');

    const auditHtml = state.auditLogs.length === 0
      ? '<div class="rpa-muted">' + esc(t('noAudit')) + '</div>'
      : state.auditLogs.slice(0, 20).map((a) =>
          '<div class="rpa-list-item">' +
            '<div class="rpa-row-between"><span class="rpa-mono" style="font-weight:700">' + esc(a.event_type) + '</span><span class="rpa-muted">' + esc(a.created_at || '') + '</span></div>' +
            '<div class="rpa-mono rpa-muted">' + esc(a.session_id || '') + (a.turn_id ? ' / ' + esc(a.turn_id) : '') + '</div>' +
          '</div>'
        ).join('');

    return (
      '<div class="rpa-card"><div class="rpa-section-title">' + icon('history', 16) + '<span>' + esc(t('sessionsTitle')) + '</span></div><div class="rpa-list">' + sessHtml + '</div></div>' +
      '<div class="rpa-card"><div class="rpa-section-title">' + icon('shield', 16) + '<span>' + esc(t('auditTitle')) + '</span></div><div class="rpa-list">' + auditHtml + '</div></div>'
    );
  }

  function renderSettingsTab() {
    const ver = (state.dashboard && state.dashboard.version) || '0.0.1';
    return (
      '<div class="rpa-card">' +
        '<div class="rpa-section-title">' + icon('palette', 16) + '<span>' + esc(t('themeTitle')) + '</span></div>' +
        '<div class="rpa-field"><label>' + esc(t('themeMode')) + '</label>' +
          '<div class="rpa-seg">' +
            [['system', t('themeSystem')], ['light', t('themeLight')], ['dark', t('themeDark')]].map(([m, label]) =>
              '<button type="button" data-theme-mode="' + m + '" class="' + (state.themeMode === m ? 'active' : '') + '">' + esc(label) + '</button>'
            ).join('') +
          '</div>' +
        '</div>' +
        '<div class="rpa-field"><label>' + esc(t('seedColor')) + '</label>' +
          '<div class="rpa-swatch-row">' +
            SEED_PRESETS.map((c) =>
              '<button type="button" class="rpa-swatch' + (state.themeSeed.toLowerCase() === c ? ' active' : '') +
              '" style="background:' + c + '" data-seed="' + c + '" aria-label="' + c + '"></button>'
            ).join('') +
            '<input type="color" id="rpa-seed-picker" value="' + esc(state.themeSeed) + '" style="width:32px;height:28px;border:none;background:none;cursor:pointer" />' +
          '</div>' +
        '</div>' +
        '<div class="rpa-field"><label>' + esc(t('language')) + '</label>' +
          '<div class="rpa-seg">' +
            '<button type="button" data-lang="zh" class="' + (state.lang === 'zh' ? 'active' : '') + '">简体中文</button>' +
            '<button type="button" data-lang="en" class="' + (state.lang === 'en' ? 'active' : '') + '">English</button>' +
          '</div>' +
        '</div>' +
      '</div>' +
      '<div class="rpa-card">' +
        '<div class="rpa-section-title">' + icon('info', 16) + '<span>' + esc(t('aboutTitle')) + ' (v' + esc(ver) + ')</span></div>' +
        '<div class="rpa-muted">' + esc(t('aboutDesc')) + '</div>' +
      '</div>'
    );
  }

  let lastRenderKey = '';
  let lastRenderedTurnId = '';
  let lastRenderedTurnStatus = '';

  function renderBody(force) {
    const body = $('rpa-body');
    if (!body) return;
    // Preserve live textarea focus & draft ONLY while staying on the SAME turn & status
    // (if a brand-new turn arrives or status transitions, always re-render immediately!).
    const activeEl = shadow.activeElement;
    const isTypingInReply = activeEl && activeEl.id === 'rpa-reply-input';
    const turn = getSelectedTurn();
    const curTurnId = turn ? turn.turn_id : '';
    const curTurnStatus = turn ? turn.status : '';
    const turnChanged = (curTurnId !== lastRenderedTurnId || curTurnStatus !== lastRenderedTurnStatus);
    const key = JSON.stringify({
      tab: state.tab,
      lang: state.lang,
      theme: state.themeMode,
      seed: state.themeSeed,
      expanded: state.promptExpanded,
      submitting: state.submitting,
      turnId: curTurnId,
      turnStatus: curTurnStatus,
      turnUpdated: turn ? turn.updated_at : '',
      turnMode: turn ? turn.sync_mode : '',
      turnPromptLen: turn && turn.prompt_text ? turn.prompt_text.length : 0,
      activeCount: getActiveTurns().length,
      profilesCount: (state.dashboard && state.dashboard.profiles && state.dashboard.profiles.length) || 0,
      sessionsCount: (state.dashboard && state.dashboard.sessions && state.dashboard.sessions.length) || 0,
      auditCount: state.auditLogs.length,
    });
    if (!force && (key === lastRenderKey || (isTypingInReply && state.tab === 'relay' && !turnChanged))) {
      return;
    }
    lastRenderKey = key;
    lastRenderedTurnId = curTurnId;
    lastRenderedTurnStatus = curTurnStatus;

    if (state.tab === 'relay') body.innerHTML = renderRelayTab();
    else if (state.tab === 'profiles') body.innerHTML = renderProfilesTab();
    else if (state.tab === 'sessions') body.innerHTML = renderSessionsTab();
    else body.innerHTML = renderSettingsTab();
  }

  function setDrawerOpen(open) {
    state.open = open;
    $('rpa-backdrop').classList.toggle('open', open);
    $('rpa-drawer').classList.toggle('open', open);
    if (open) {
      renderHeaderAndTabs();
      renderBody(true);
    }
  }

  async function persistSettings(patch) {
    const r = await rpc('POST', '/api/v1/settings', patch);
    if (r.ok && r.data && r.data.settings) {
      syncSettingsFromObject(r.data.settings);
    }
    applyTheme(host);
    renderFab();
    renderHeaderAndTabs();
    renderBody(true);
  }

  function syncSettingsFromObject(s) {
    if (!s || typeof s !== 'object') return;
    if (s.language === 'zh' || s.language === 'en') state.lang = s.language;
    if (s.theme_mode === 'system' || s.theme_mode === 'light' || s.theme_mode === 'dark') state.themeMode = s.theme_mode;
    if (typeof s.theme_seed === 'string' && /^#[0-9a-fA-F]{6}$/.test(s.theme_seed)) state.themeSeed = s.theme_seed;
  }

  async function refreshState(forceRender) {
    try {
      const dash = await fetchDashboard();
      if (!dash) return;
      state.dashboard = dash;
      syncSettingsFromObject(dash.settings);
      applyTheme(host);

      const active = getActiveTurns();
      if (active.length > 0) {
        const newest = active[0];
        if (newest.turn_id !== state.lastAutoOpenedTurnId &&
            (newest.status === 'WAITING_USER_REPLY' || newest.status === 'EXPORT_READY')) {
          state.lastAutoOpenedTurnId = newest.turn_id;
          state.selectedTurnId = newest.turn_id;
          setDrawerOpen(true);
        }
      }
      renderFab();
      if (state.open) {
        renderHeaderAndTabs();
        renderBody(Boolean(forceRender));
      }
    } catch {
      // Transient poll errors are ignored silently
    }
  }

  async function loadAuditLogs() {
    const r = await rpc('GET', '/api/v1/audit');
    if (r.ok && r.data && Array.isArray(r.data.logs)) {
      state.auditLogs = r.data.logs;
      renderBody(true);
    }
  }

  async function handleSubmitReply() {
    const turn = getSelectedTurn();
    if (!turn || state.submitting) return;
    const raw = (state.drafts[turn.turn_id] || '').trim();
    if (!raw) return;
    state.submitting = true;
    renderBody(true);
    try {
      const r = await rpc('POST', `/api/v1/turns/${encodeURIComponent(turn.turn_id)}/reply`, { raw_text: raw });
      if (r.data && r.data.ok) {
        delete state.drafts[turn.turn_id];
        state.lastValidationErr = null;
        showToast(t('submitted'));
      } else {
        state.lastValidationErr = {
          turnId: turn.turn_id,
          code: (r.data && r.data.error_code) || 'VALIDATION_ERROR',
          msg: (r.data && r.data.error_message) || 'Validation failed',
          retryPrompt: (r.data && r.data.validation && r.data.validation.retry_prompt) || (r.data && r.data.turn && r.data.turn.retry_prompt) || '',
        };
      }
    } finally {
      state.submitting = false;
      await refreshState(true);
    }
  }

  // ── Event Wiring ───────────────────────────────────────────────────────
  $('rpa-fab').addEventListener('click', () => setDrawerOpen(!state.open));
  $('rpa-backdrop').addEventListener('click', () => setDrawerOpen(false));
  $('rpa-close-btn').addEventListener('click', () => setDrawerOpen(false));
  $('rpa-refresh-btn').addEventListener('click', () => {
    void refreshState(true);
    if (state.tab === 'sessions') void loadAuditLogs();
  });

  window.addEventListener('keydown', (e) => {
    if (e.key === 'Escape' && state.open) setDrawerOpen(false);
  });

  $('rpa-tabs').addEventListener('click', (e) => {
    const btn = e.target.closest('[data-tab]');
    if (!btn) return;
    state.tab = btn.getAttribute('data-tab');
    renderHeaderAndTabs();
    renderBody(true);
    if (state.tab === 'sessions') void loadAuditLogs();
  });

  $('rpa-body').addEventListener('input', (e) => {
    if (e.target && e.target.id === 'rpa-reply-input') {
      const turn = getSelectedTurn();
      if (turn) state.drafts[turn.turn_id] = e.target.value;
    } else if (e.target && e.target.id === 'rpa-seed-picker') {
      state.themeSeed = e.target.value;
      applyTheme(host);
    }
  });

  $('rpa-body').addEventListener('change', (e) => {
    if (e.target && e.target.id === 'rpa-seed-picker') {
      void persistSettings({ theme_seed: e.target.value });
    }
  });

  $('rpa-body').addEventListener('keydown', (e) => {
    if (e.target && e.target.id === 'rpa-reply-input' && (e.ctrlKey || e.metaKey) && e.key === 'Enter') {
      e.preventDefault();
      void handleSubmitReply();
    }
  });

  $('rpa-body').addEventListener('click', async (e) => {
    const btn = e.target.closest('button');
    if (!btn) return;

    const selTurn = btn.getAttribute('data-select-turn');
    if (selTurn) {
      state.selectedTurnId = selTurn;
      renderBody(true);
      return;
    }

    const syncMode = btn.getAttribute('data-sync-mode');
    if (syncMode) {
      const turn = getSelectedTurn();
      if (!turn) return;
      await rpc('POST', `/api/v1/sessions/${encodeURIComponent(turn.session_id)}/context-mode`, { mode: syncMode });
      showToast(t('switchedMode'));
      await refreshState(true);
      return;
    }

    const useProf = btn.getAttribute('data-use-profile');
    if (useProf) {
      const turn = getSelectedTurn();
      if (!turn) return;
      await rpc('POST', `/api/v1/sessions/${encodeURIComponent(turn.session_id)}/profile`, { profile_id: useProf });
      showToast(t('profileSwitched'));
      await refreshState(true);
      return;
    }

    const delProf = btn.getAttribute('data-del-profile');
    if (delProf) {
      await rpc('DELETE', `/api/v1/profiles/${encodeURIComponent(delProf)}`);
      showToast(t('profileDeleted'));
      await refreshState(true);
      return;
    }

    const themeMode = btn.getAttribute('data-theme-mode');
    if (themeMode) {
      await persistSettings({ theme_mode: themeMode });
      return;
    }

    const seed = btn.getAttribute('data-seed');
    if (seed) {
      await persistSettings({ theme_seed: seed });
      return;
    }

    const lang = btn.getAttribute('data-lang');
    if (lang) {
      await persistSettings({ language: lang });
      return;
    }

    const act = btn.getAttribute('data-act');
    const turn = getSelectedTurn();
    if (act === 'copy-prompt' && turn) {
      await copyText(turn.prompt_text || '');
    } else if (act === 'copy-retry' && turn) {
      const retry = turn.retry_prompt || (state.lastValidationErr && state.lastValidationErr.retryPrompt) || '';
      if (retry) await copyText(retry);
    } else if (act === 'fix-tag-submit' && turn) {
      const expectedTag = `${turn.session_id}/${turn.turn_number}/${turn.request_nonce}`;
      const sourceText = (state.drafts[turn.turn_id] || turn.raw_response || '').trim();
      if (!sourceText) return;
      const fixed = sourceText.replace(/"tag"\s*:\s*"[^"]*"/g, `"tag":"${expectedTag}"`);
      state.drafts[turn.turn_id] = fixed;
      const ta = $('rpa-reply-input');
      if (ta) ta.value = fixed;
      await handleSubmitReply();
    } else if (act === 'toggle-expand') {
      state.promptExpanded = !state.promptExpanded;
      renderBody(true);
    } else if (act === 'open-req-dir' && turn) {
      await rpc('POST', `/api/v1/turns/${encodeURIComponent(turn.turn_id)}/open-request-dir`, {});
    } else if (act === 'open-art-dir' && turn) {
      await rpc('POST', `/api/v1/turns/${encodeURIComponent(turn.turn_id)}/open-artifacts-dir`, {});
    } else if (act === 'approve-export' && turn) {
      await rpc('POST', `/api/v1/turns/${encodeURIComponent(turn.turn_id)}/approve-export`, {});
      showToast(t('exportApproved'));
      await refreshState(true);
    } else if (act === 'new-chat' && turn) {
      await rpc('POST', `/api/v1/sessions/${encodeURIComponent(turn.session_id)}/new-web-chat`, {});
      showToast(t('switchedNewChat'));
      await refreshState(true);
    } else if (act === 'cancel-turn' && turn) {
      await rpc('POST', `/api/v1/turns/${encodeURIComponent(turn.turn_id)}/cancel`, { reason: 'Cancelled in RPA drawer' });
      showToast(t('cancelled'));
      await refreshState(true);
    } else if (act === 'rescan' && turn) {
      await rpc('POST', `/api/v1/turns/${encodeURIComponent(turn.turn_id)}/rescan`, {});
      showToast(t('rescanDone'));
      await refreshState(true);
    } else if (act === 'read-clip' && turn) {
      const r = await rpc('GET', '/api/v1/clipboard/read');
      if (r.ok && r.data && typeof r.data.text === 'string') {
        state.drafts[turn.turn_id] = r.data.text;
        const ta = $('rpa-reply-input');
        if (ta) ta.value = r.data.text;
        showToast(t('clipboardRead'));
      }
    } else if (act === 'submit-reply') {
      await handleSubmitReply();
    } else if (act === 'save-profile') {
      const id = ($('rpa-prof-id') && $('rpa-prof-id').value.trim()) || '';
      const displayName = ($('rpa-prof-name') && $('rpa-prof-name').value.trim()) || id;
      const inputMode = ($('rpa-prof-mode') && $('rpa-prof-mode').value) || 'plain_text';
      const maxFiles = parseInt(($('rpa-prof-maxfiles') && $('rpa-prof-maxfiles').value) || '5', 10) || 5;
      if (!id) return;
      const r = await rpc('POST', '/api/v1/profiles', {
        id,
        display_name: displayName,
        input: {
          mode: inputMode,
          max_files: maxFiles,
          supports_images: inputMode !== 'plain_text',
          supports_zip: inputMode === 'zip_store',
        },
        context: { default_mode: 'delta' },
      });
      if (r.ok && r.data && r.data.ok) {
        showToast(t('profileSaved'));
        await refreshState(true);
      } else {
        showToast((r.data && r.data.error) || 'Failed to save profile');
      }
    }
  });

  if (window.matchMedia) {
    try {
      window.matchMedia('(prefers-color-scheme: dark)').addEventListener('change', () => applyTheme(host));
    } catch {
      // ignore older matchMedia
    }
  }

  // Initial render & lightweight 1.5s poll loop (paused when tab hidden)
  applyTheme(host);
  renderFab();
  void refreshState(true);
  setInterval(() => {
    if (document.visibilityState === 'visible') {
      void refreshState(false);
    }
  }, 1500);
})();
