// LiteTheme.h — WinShunLite 视觉主题（亮色 / 深色）
//
// 风格基准：macOS（Apple）系统观感 —— 系统灰底、单一 secondary 灰、
// 柔和圆角、低存在感阴影、留白充足。不是 Everything 的高密度工具风，
// 也不是 WinUI 3 的云母风。毛玻璃只提供质感，圆角/阴影由接入方自绘。
//
// 纯数据头文件，C++17，零依赖：不 #include 任何项目或系统头文件。
// 颜色类型约定：
//   - 不透明颜色：unsigned long，COLORREF 布局 0x00BBGGRR（与 Win32 COLORREF 一致，
//     直接可传给 CreateSolidBrush / SetTextColor / SetBkColor）。
//   - 半透明颜色：unsigned int，ARGB 布局 0xAARRGGBB（与 GDI+ / D2D / DWM 合成约定一致；
//     若接入方内部用 COLORREF+alpha，请自行拆分 alpha 通道）。
// 尺寸基准：96 DPI 下的逻辑像素，接入方按现有 px(v, dpi) 缩放。
// 字重：与 DWrite / GDI 习惯一致的数值（400=Regular，600=SemiBold；
//        Win32 CreateFontW 的 FW_SEMIBOLD 恰好等于 600，可直接互换）。

#pragma once

namespace ltheme {

// ---------------------------------------------------------------------------
// 窗口与圆角（96 DPI 逻辑像素）
// ---------------------------------------------------------------------------

// 圆角半径。12px：macOS 窗口/面板的连续圆角观感（macOS 实际约 10-12px，
// 且是"连续曲率"圆角，GDI 圆角矩形只能近似）。比 Win10 Fluent 的 8px
// 更柔和，是 Apple 风的第一识别点。现状 LiteWindow.cpp 用 10 做
// Win10 region 回退，合并时改用本值即可，路径不变。
inline constexpr int kCornerRadius = 12;

// 输入框圆角（契约外追加）。Apple 的搜索框是圆角矩形而非直角下划线，
// 半径取窗口圆角的一半左右：6px 在 32px 高的输入框上是标准药丸感
// 但不过分（全圆角 16px 会显得像 iOS 胶囊，桌面端不必要）。
inline constexpr int kEditCornerRadius = 6;

// 窗口宽度。现状创建尺寸 720px（LiteWindow.cpp:329），保持不变。
// Spotlight 观感偏窄（~640px），但 WinShunLite 要容纳长路径 + 徽章，
// 720 是"Apple 布局 + Everything 内容量"的折中；若接入方想更像
// Spotlight 可降到 660，路径会多出一行省略号，属可接受代价。
inline constexpr int kWindowWidth = 720;
// Content hits need room for the source position and a readable excerpt.
inline constexpr int kContentWindowWidth = 960;

// 窗口最大高度。现状固定 460px；600px 约可见 9-10 行结果。
// macOS 列表本身就偏"高而窄"，600 与 Spotlight 的纵横比接近。
// 接入方按结果数自适应高度、封顶于此值。
inline constexpr int kWindowMaxHeight = 600;

// 窗口四周留白。现状 kPad=10（LiteWindow.cpp:27）。
// Apple 风格留白更足：横向 12 对齐 macOS 窗口内容边距观感，
// 纵向保持 10（顶部贴屏幕上缘，再大显得浮）。
inline constexpr int kWindowPadX = 12;
inline constexpr int kWindowPadY = 10;

// ---------------------------------------------------------------------------
// 颜色 —— 亮色主题（COLORREF 0x00BBGGRR；kBgGlass 为 ARGB 0xAARRGGBB）
// Apple 亮色基调：系统灰 #F5F5F7（Apple 官网/系统设置的招牌灰）、
// 正文 #1D1D1F、secondary #6E6E73、系统蓝 #007AFF。
// ---------------------------------------------------------------------------

// 窗口底色（不透明兜底）。#F5F5F7 是 Apple 的 signature light gray：
// 不是白也不是冷灰，是"带一点暖的浅灰"，让白色输入框浮起、
// 也让毛玻璃实心模式不死白。所有正文色在其上对比度 > 4.5:1。
inline constexpr unsigned long kBg = 0x00F7F5F5;  // #F5F5F7

// 毛玻璃模式窗口底（ARGB）。近白 #FCFCFE + alpha 240（~94%）：
// Apple vibrancy 的高不透明度档——壁纸只贡献约 6% 色调。
// alpha 定在 240 而非更低：次级文本 #656569 要在"最坏壁纸"
// （纯黑底）假设下保住 4.5:1，对比度核算见 THEME_NOTES。
// 94% 仍有轻微磨砂感；若接入方走系统 acrylic API，
// tint 色取本值 RGB 部分（#FCFCFE），alpha 由系统管。
inline constexpr unsigned int kBgGlass = 0xF0FCFCFE;  // #FCFCFE @ 94%

// 输入框底色。纯白：Apple 的搜索/输入控件在灰底上就是白卡，
// 层级关系一目了然。
inline constexpr unsigned long kEditBg = 0x00FFFFFF;  // #FFFFFF

// 输入框边框色。#D2D2D7：Apple 的 hairline 分隔灰，
// 在白底上几乎隐形、在灰底上刚好可辨；聚焦态由接入方换 kCaret 色。
inline constexpr unsigned long kEditBorder = 0x00D7D2D2;  // #D2D2D7

// 结果行悬停底色。#ECECEF：比窗口底深约 3% 明度，Apple 的
// hover 观感就是"几乎看不见的灰雾"，不发卡、不脏。
inline constexpr unsigned long kRowHover = 0x00EFECEC;  // #ECECEF

// 结果行选中底色。#DCE9FA：Apple 风格的"浅蓝洗"——比 Everything 的
// 高饱和浅蓝更灰更柔，接近 macOS 侧栏选中/Spotlight 的观感；
// 不用 accent 实色 tint，避免在玻璃底上颜色随壁纸漂移。
inline constexpr unsigned long kRowSelected = 0x00FAE9DC;  // #DCE9FA

// 文件名文字色。#1D1D1F：Apple 的标准正文色（不是纯黑），
// 微暖的深灰让长时间扫读不刺眼，是 Apple "不纯黑"美学的核心。
inline constexpr unsigned long kTitle = 0x001F1D1D;  // #1D1D1F

// 路径/辅助文字色。#656569：Apple secondary #6E6E73 压暗约 5%——
// 原值在毛玻璃最坏壁纸（纯黑底 + 94% alpha）下对比度只有 ~4.3，
// 压暗后 ~4.9 达标；观感上与 Apple 灰几乎无差（明度差 <2%）。
// Apple 惯例：次级信息共用一档灰，层级靠字号和位置区分。
inline constexpr unsigned long kSub = 0x00696565;  // #656569

// 内容搜索片段色。同 kSub：Apple 不做三级灰。
// 若接入方想要更明显的层次，用斜体/缩进而非再加一个灰。
inline constexpr unsigned long kSnippet = 0x00696565;  // #656569（同 kSub）

// 状态栏文字色。同 Apple secondary 灰族。状态栏是最低频信息，
// 但内容是计数/路径等短文本，需要可读，故不取更浅的 tertiary。
inline constexpr unsigned long kStatusText = 0x00696565;  // #656569

// "内容"/排序徽章底色。#0066CC：Apple 早期系统蓝（macOS 链接蓝），
// 比 #007AFF 深一档——#007AFF 白字对比度只有 ~4.0 不达标，
// #0066CC 白字 ~5.0 达标，观感上仍是"Apple 蓝"。
// 徽章用实色不做半透明 tint，保证毛玻璃底上颜色稳定。
inline constexpr unsigned long kBadgeBg = 0x00CC6600;  // #0066CC

// 徽章文字色。白色，与 kBadgeBg 配对 ~5.0:1。
inline constexpr unsigned long kBadgeText = 0x00FFFFFF;  // #FFFFFF

// 空结果提示文字色。#8E8E93：Apple 的 tertiary label 色，
// 专门用于"最不重要的提示"，对比度 ~3.2:1 有意为之
// （非关键路径，WCAG 不要求 4.5）。
inline constexpr unsigned long kHintText = 0x00938E8E;  // #8E8E93

// 分隔线色。#E5E5EA：Apple 的 separator 色，比 kEditBorder 亮一档，
// 只做区块间的轻分割，不抢视线。
inline constexpr unsigned long kDivider = 0x00EAE5E5;  // #E5E5EA

// 输入光标色。#007AFF：Apple 系统蓝。光标是图形元素不是文字，
// 3:1 非文本对比度即可，#007AFF 对白底 ~4.0 达标。
// 全窗口唯一的高饱和色相，克制使用。
inline constexpr unsigned long kCaret = 0x00FF7A00;  // #007AFF

// 搜索命中高亮色（契约外追加）。命中片段用 Apple 系统蓝，
// 与光标同色相；文字本身仍用 kTitle 深色，靠颜色而非加粗区分。
inline constexpr unsigned long kMatchColor = 0x00FF7A00;  // #007AFF

// ---------------------------------------------------------------------------
// 颜色 —— 深色主题（macOS dark 风，与亮色一一对应）
// Apple 深色基调：窗口 #1E1E1E、抬升层 #2C2C2E、正文 #F5F5F7、
// secondary #98989D、深色 accent #0A84FF。
// ---------------------------------------------------------------------------

inline constexpr unsigned long DarkBg = 0x001E1E1E;        // #1E1E1E 窗口实心兜底
inline constexpr unsigned int DarkBgGlass = 0xF02C2C2E;    // #2C2C2E @ 94%（Apple 抬升层色）
inline constexpr unsigned long DarkEditBg = 0x001E1E1E;    // #1E1E1E 输入框：Apple 深色输入是
                                                             // "内凹"观感，比玻璃底更暗一档
inline constexpr unsigned long DarkEditBorder = 0x004A4848; // #48484A 边框（深色下要亮于底才可见）
inline constexpr unsigned long DarkRowHover = 0x003C3A3A;   // #3A3A3C 悬停（Apple dark hover 灰）
inline constexpr unsigned long DarkRowSelected = 0x00664A2E; // #2E4A66 选中：Apple 深色 accent 的
                                                             // 深色 tint 版（#0A84FF 在深底上过亮，
                                                             // 直接实色会突兀，取其深混色）
inline constexpr unsigned long DarkTitle = 0x00F7F5F5;      // #F5F5F7 近白正文（Apple 标准）
inline constexpr unsigned long DarkSub = 0x00ADA8A8;       // #A8A8AD：Apple dark secondary
                                                             // #98989D 提亮约 8%——原值在毛玻璃
                                                             // 最坏壁纸（纯白底）下对比度 ~4.1，
                                                             // 提亮后 ~4.9 达标
inline constexpr unsigned long DarkSnippet = 0x00ADA8A8;    // #A8A8AD 同 kSub（Apple 单档次级灰）
inline constexpr unsigned long DarkStatusText = 0x00ADA8A8; // #A8A8AD
inline constexpr unsigned long DarkBadgeBg = 0x00CC6600;    // #0066CC 深色下沿用：Apple 深色
                                                             // accent #0A84FF 白字对比度仅 ~3.6，
                                                             // 徽章可读性优先
inline constexpr unsigned long DarkBadgeText = 0x00FFFFFF;  // #FFFFFF
inline constexpr unsigned long DarkHintText = 0x00938E8E;   // #8E8E93 Apple dark tertiary
inline constexpr unsigned long DarkDivider = 0x003A3838;    // #38383A Apple dark separator
inline constexpr unsigned long DarkCaret = 0x000AFF84;      // #0A84FF Apple dark accent（亮一档
                                                             // 的蓝在深底上才有存在感）
inline constexpr unsigned long DarkMatchColor = 0x000AFF84; // #0A84FF

// ---------------------------------------------------------------------------
// 毛玻璃参数（alpha 建议值，0-255）
// 说明：真正的模糊由 DwmEnableBlurBehind / SetWindowCompositionAttribute
// （Win10 亚克力）或 Mica / NSVisualEffectView 风格的系统材质（Win11）
// 提供，本主题只给颜色与 alpha。Apple vibrancy 的哲学是
// "高度不透明的磨砂"——材质服务于可读性，不是通透秀。
// kBgGlass / DarkBgGlass 已把 alpha 烘进 ARGB；以下两个常量供接入方
// 在"底色 + 独立 alpha 图层"的合成管线里直接取用。
// ---------------------------------------------------------------------------

// 窗口底 alpha 建议值。240 ≈ 94%：对齐 kBgGlass/DarkBgGlass 的 0xF0。
// Apple vibrancy 高不透明度档；定 240 是为让次级文本在最坏壁纸
// 假设下保住 4.5:1（推导见 THEME_NOTES）。94% 仍有轻微磨砂感。
inline constexpr int kGlassAlphaBg = 240;

// 面板/控件底 alpha 建议值（输入框、徽章、行 hover 的叠加层等）。
// 比窗口底低一档：面板要比底色"实"以区分层级，但不能实心到失去材质感。
inline constexpr int kGlassAlphaPanel = 200;

// ---------------------------------------------------------------------------
// 字体与排版
// ---------------------------------------------------------------------------

// 字体族。Segoe UI 是 Win10/11 系统 UI 字体，WinShunLite 现状已用
// （LiteWindow.cpp:412）。Apple 用 SF Pro，Windows 上无对应系统字体，
// Segoe UI 是最接近的系统原生选择（中英文混排也最好）；
// Win11 上 Segoe UI Variable 会自动提供可变字重。
inline constexpr const wchar_t* kFontFamily = L"Segoe UI";

// 输入框/标题字号与字重。15px + SemiBold(600)：Apple 搜索框观感，
// macOS Spotlight 输入约 17-20pt（≈22-26px）但那是独立窗口的尺度；
// WinShunLite 是紧凑弹窗，15px 半粗在密度和存在感间平衡。
// 现状即 15px + FW_SEMIBOLD，零改动继承。
inline constexpr int kTitleSize = 15;
inline constexpr int kTitleWeight = 600;  // FW_SEMIBOLD

// 结果文件名。14px regular：Everything/Apple 列表都是 regular 字重，
// 扫读场景 semibold 反而吵。现状用 15px semibold 画名字，
// 若合并方想保留现状观感，把 kNameWeight 改 600 即可。
inline constexpr int kNameSize = 14;
inline constexpr int kNameWeight = 400;  // FW_NORMAL

// 结果路径字号。12px：Apple 次级信息常规档，1080p 下清晰。
inline constexpr int kPathSize = 12;

// 内容片段字号。与路径同号同色（Apple 惯例：次级信息同档呈现）。
inline constexpr int kSnippetSize = 12;

// 状态栏字号。11px：macOS 状态栏就是比正文小一档的灰字。
inline constexpr int kStatusSize = 11;

// 图标尺寸。16px：现状即 px(16)（LiteWindow.cpp:802），
// macOS 列表小图标档也是 16-20px 区间。
inline constexpr int kIconSize = 16;

// 行高（两行结果行：文件名 + 路径）。48px：Apple 列表行
// （Finder/邮件）约 44-52px，取中值。现状 42px 偏紧；
// 三行 content 行用下方 kRowHeightTall。
inline constexpr int kRowHeight = 48;

// 行内水平留白。12px：与窗口 padX 对齐（kWindowPadX=12），
// 行首与输入框文字左缘视觉对齐，Apple 布局的"内容同轴"原则。
// 现状 padX=8，合并时随窗口 pad 一起改。
inline constexpr int kPadX = 12;

// ---------------------------------------------------------------------------
// 契约外追加常量（接入方可选用；名字冲突时以本文件为准可自行删改）
// ---------------------------------------------------------------------------

// 区块间距。8px：比现状 kGap=6 宽松，Apple 留白哲学；
// 输入框-结果区-状态栏三段之间呼吸感更足。
inline constexpr int kGap = 8;

// 输入框高度。32px：现状 34px。Apple 搜索控件偏扁，
// 32px 装 15px 字仍宽松；若合并方担心 EDIT 子窗口裁切可回退 34。
inline constexpr int kInputHeight = 32;

// 状态栏高度。22px：现状 24px。macOS 状态栏很薄，
// 22px 装 11px 字够用且更退后。
inline constexpr int kStatusHeight = 22;

// 类型条高度（不限 / 文件夹 / 文档 …）。30px：11px 字装得下，
// 与状态栏同一字级，读起来是一条"筛选带"而不是第二排按钮。
// 只在结果区上方常驻，结果区高度相应少这么多。
inline constexpr int kTypeStripHeight = 30;

// 三行行高（content 命中行：文件名 + 出处 + 片段）。60px：
// 14px 名(19px 行带) + 12px 出处(16px) + 12px 片段(16px)
// + 上下留白 ≈ 58-60，取 60 保证 12px 字不被行带裁切。
inline constexpr int kRowHeightTall = 60;

// 紧凑单行行高（仅文件名一行）。40px：结果很多时的密度档，
// 仍不低于 macOS 最小可点行高。
inline constexpr int kRowHeightCompact = 40;

// 阴影参数（供 alpha 合成层使用）。
// Apple 阴影哲学：大而软、低存在感——模糊半径大（32px）、
// 透明度低（~18%）、偏移小而柔（y+6）。不是 Win10 那种
// 小而实的投影，也不是 WinUI 的重投影。
inline constexpr unsigned int kShadowColor = 0x2E000000;  // 黑色 @ ~18%
inline constexpr int kShadowBlur = 32;                    // 高斯模糊半径 px
inline constexpr int kShadowOffsetY = 6;                  // 向下偏移 px

}  // namespace ltheme
