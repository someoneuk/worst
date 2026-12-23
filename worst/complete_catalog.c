// Worst - editor autocomplete catalog: suggestion tables + ranking.
//
// This is the ONLY file to edit when the completion lists need to grow.
// Layout of the file:
//   1. small entry macros
//   2. keyword / global / snippet tables (plain-identifier completions)
//   3. member tables per library object and per Roblox class
//   4. the member registry (name -> table) that ties 3. to typed code
//   5. matching, scoring, document words, class inference, public API
//
// Member resolution order for `obj.` / `obj:`:
//   a. a table registered for the object name itself (task, math, game,
//      player, humanoid, part, ... heuristics included)
//   b. the class inferred from assignments in the document
//      (`local p = Instance.new("Part")`, `:WaitForChild("Humanoid")`,
//      `game.Players.LocalPlayer`, `local h: Humanoid = ...`)
//   c. the generic Instance table (also merged under every Instance class)

#include "complete_catalog.h"

#include <stdlib.h>
#include <string.h>
#include <wchar.h>

typedef struct CompEntry
{
    const wchar_t* insert;
    const wchar_t* label;
    const wchar_t* detail;
    int kind;
} CompEntry;

// Entry shorthand: KW keyword, FN function (inserts "("), VAR variable,
// CLS class, MOD library module, MTH method, PRP property, CTOR `X.new(`.
#define KW(w) {w, w, L"keyword", COMP_KIND_KEYWORD}
#define FN(w) {w L"(", w, L"function", COMP_KIND_FUNCTION}
#define VAR(w) {w, w, L"variable", COMP_KIND_VARIABLE}
#define CLS(w) {w, w, L"class", COMP_KIND_CLASS}
#define MOD(w) {w, w, L"module", COMP_KIND_MODULE}
#define MTH(w, d) {w L"(", w, d, COMP_KIND_METHOD}
#define PRP(w, d) {w, w, d, COMP_KIND_PROPERTY}
#define CTOR(w, d) {w L".new(", w L".new", d, COMP_KIND_CLASS}
#define SNIP(ins, lab) {ins, lab, L"snippet", COMP_KIND_SNIPPET}

// ---------------------------------------------------------------------------
// Plain completions (no dot): Luau keywords
// ---------------------------------------------------------------------------
static const CompEntry g_keywords[] = {
    KW(L"and"), KW(L"break"), KW(L"continue"), KW(L"do"), KW(L"else"), KW(L"elseif"), KW(L"end"),
    KW(L"export"), KW(L"false"), KW(L"for"), KW(L"function"), KW(L"if"), KW(L"in"), KW(L"local"),
    KW(L"nil"), KW(L"not"), KW(L"or"), KW(L"repeat"), KW(L"return"), KW(L"then"), KW(L"true"),
    KW(L"type"), KW(L"until"), KW(L"while"),
};

// ---------------------------------------------------------------------------
// Plain completions: standard Luau globals
// ---------------------------------------------------------------------------
static const CompEntry g_globals_std[] = {
    FN(L"print"), FN(L"warn"), FN(L"error"), FN(L"assert"), FN(L"pcall"), FN(L"xpcall"), FN(L"ipairs"),
    FN(L"pairs"), FN(L"next"), FN(L"tostring"), FN(L"tonumber"), FN(L"type"), FN(L"typeof"), FN(L"select"),
    FN(L"unpack"), FN(L"require"), FN(L"loadstring"), FN(L"tick"), FN(L"wait"), FN(L"spawn"), FN(L"delay"),
    FN(L"setmetatable"), FN(L"getmetatable"), FN(L"rawget"), FN(L"rawset"), FN(L"rawequal"),
    FN(L"collectgarbage"), FN(L"newproxy"),
    VAR(L"_G"), VAR(L"_VERSION"), VAR(L"shared"), VAR(L"game"), VAR(L"workspace"), VAR(L"script"),
    VAR(L"plugin"),
    MOD(L"math"), MOD(L"string"), MOD(L"table"), MOD(L"task"), MOD(L"coroutine"), MOD(L"bit32"),
    MOD(L"buffer"), MOD(L"utf8"), MOD(L"vector"), MOD(L"os"), MOD(L"debug"), MOD(L"Enum"),
};

// Roblox datatype constructors / classes.
static const CompEntry g_globals_classes[] = {
    CTOR(L"Vector3", L"Vector3"), CTOR(L"Vector2", L"Vector2"), CTOR(L"CFrame", L"CFrame"),
    CTOR(L"Color3", L"Color3"), CTOR(L"UDim2", L"UDim2"), CTOR(L"UDim", L"UDim"),
    CTOR(L"BrickColor", L"BrickColor"), CTOR(L"Rect", L"Rect"), CTOR(L"Region3", L"Region3"),
    CTOR(L"NumberRange", L"NumberRange"), CTOR(L"NumberSequence", L"NumberSequence"),
    CTOR(L"ColorSequence", L"ColorSequence"), CTOR(L"TweenInfo", L"TweenInfo"), CTOR(L"Random", L"Random"),
    CTOR(L"DateTime", L"DateTime"), CTOR(L"Ray", L"Ray"),
    {L"Color3.fromRGB(", L"Color3.fromRGB", L"Color3", COMP_KIND_CLASS},
    {L"Color3.fromHSV(", L"Color3.fromHSV", L"Color3", COMP_KIND_CLASS},
    {L"Color3.fromHex(", L"Color3.fromHex", L"Color3", COMP_KIND_CLASS},
    {L"Color3.fromColor3(", L"Color3.fromColor3", L"Color3", COMP_KIND_CLASS},
    {L"DateTime.now(", L"DateTime.now", L"DateTime", COMP_KIND_CLASS},
    {L"Instance.new(", L"Instance.new", L"Instance", COMP_KIND_CLASS},
    CLS(L"Vector3"), CLS(L"Vector2"), CLS(L"CFrame"), CLS(L"Color3"), CLS(L"UDim2"), CLS(L"UDim"),
    CLS(L"Instance"), CLS(L"BrickColor"), CLS(L"Enum"), CLS(L"Faces"), CLS(L"Axes"), CLS(L"PhysicalProperties"),
};

// ---------------------------------------------------------------------------
// Plain completions: executor (UNC/sUNC) globals this module implements
// ---------------------------------------------------------------------------
static const CompEntry g_globals_executor[] = {
    FN(L"getgenv"), FN(L"getrenv"), FN(L"getsenv"), FN(L"identifyexecutor"), FN(L"getexecutorname"),
    FN(L"getexecutorversion"), FN(L"gethui"), FN(L"setclipboard"), FN(L"writefile"), FN(L"readfile"),
    FN(L"appendfile"), FN(L"makefolder"), FN(L"delfolder"), FN(L"delfile"), FN(L"listfiles"), FN(L"isfile"),
    FN(L"isfolder"), FN(L"hookfunction"), FN(L"hookmetamethod"), FN(L"newcclosure"), FN(L"checkcaller"),
    FN(L"isexecutorclosure"), FN(L"getconnections"), FN(L"getscriptbytecode"), FN(L"getscriptclosure"),
    FN(L"getscripthash"), FN(L"decompile"), FN(L"setfpscap"), FN(L"getfpscap"), FN(L"queue_on_teleport"),
    FN(L"queueonteleport"), FN(L"firesignal"), FN(L"fireclickdetector"), FN(L"cloneref"), FN(L"setnamecallmethod"),
    FN(L"getrawmetatable"), FN(L"setrawmetatable"), FN(L"setreadonly"), FN(L"isreadonly"), FN(L"getinstances"),
    FN(L"getnilinstances"), FN(L"getscripts"), FN(L"isnetworkowner"), FN(L"setnetworkowner"),
    FN(L"setthreadidentity"), FN(L"getthreadidentity"), FN(L"isscriptable"), FN(L"setscriptable"),
    FN(L"setconnectioncolor"), FN(L"getsynasset"), FN(L"protectgui"), FN(L"setscriptable"),
};

// ---------------------------------------------------------------------------
// Snippets (multi-line inserts; caret is left at the end of the insert)
// ---------------------------------------------------------------------------
static const CompEntry g_snippets[] = {
    SNIP(L"for i = 1, 10 do\r\n\t\r\nend", L"for loop"),
    SNIP(L"for _, v in ipairs({}) do\r\n\t\r\nend", L"for ipairs loop"),
    SNIP(L"while true do\r\n\t\r\nend", L"while loop"),
    SNIP(L"function name()\r\n\t\r\nend", L"function"),
    SNIP(L"if cond then\r\n\t\r\nend", L"if block"),
    SNIP(L"pcall(function()\r\n\t\r\nend)", L"pcall"),
};

// ---------------------------------------------------------------------------
// Member tables: Luau standard libraries
// ---------------------------------------------------------------------------
static const CompEntry g_members_task[] = {
    MTH(L"cancel", L"task"), MTH(L"defer", L"task"), MTH(L"delay", L"task"), MTH(L"spawn", L"task"),
    MTH(L"wait", L"task"),
};
static const CompEntry g_members_math[] = {
    MTH(L"abs", L"math"), MTH(L"acos", L"math"), MTH(L"asin", L"math"), MTH(L"atan", L"math"),
    MTH(L"atan2", L"math"), MTH(L"ceil", L"math"), MTH(L"clamp", L"math"), MTH(L"cos", L"math"),
    MTH(L"cosh", L"math"), MTH(L"deg", L"math"), MTH(L"exp", L"math"), MTH(L"floor", L"math"),
    MTH(L"fmod", L"math"), MTH(L"frexp", L"math"), MTH(L"ldexp", L"math"), MTH(L"log", L"math"),
    MTH(L"log10", L"math"), MTH(L"max", L"math"), MTH(L"min", L"math"), MTH(L"modf", L"math"),
    MTH(L"noise", L"math"), MTH(L"pow", L"math"), MTH(L"rad", L"math"), MTH(L"random", L"math"),
    MTH(L"randomseed", L"math"), MTH(L"round", L"math"), MTH(L"sign", L"math"), MTH(L"sin", L"math"),
    MTH(L"sinh", L"math"), MTH(L"sqrt", L"math"), MTH(L"tan", L"math"), MTH(L"tanh", L"math"),
    PRP(L"pi", L"math"), PRP(L"huge", L"math"), PRP(L"maxinteger", L"math"), PRP(L"mininteger", L"math"),
};
static const CompEntry g_members_string[] = {
    MTH(L"byte", L"string"), MTH(L"char", L"string"), MTH(L"dump", L"string"), MTH(L"find", L"string"),
    MTH(L"format", L"string"), MTH(L"gmatch", L"string"), MTH(L"gsub", L"string"), MTH(L"len", L"string"),
    MTH(L"lower", L"string"), MTH(L"match", L"string"), MTH(L"rep", L"string"), MTH(L"reverse", L"string"),
    MTH(L"split", L"string"), MTH(L"sub", L"string"), MTH(L"upper", L"string"),
};
static const CompEntry g_members_table[] = {
    MTH(L"concat", L"table"), MTH(L"create", L"table"), MTH(L"find", L"table"), MTH(L"foreach", L"table"),
    MTH(L"freeze", L"table"), MTH(L"getn", L"table"), MTH(L"insert", L"table"), MTH(L"ipairs", L"table"),
    MTH(L"isfrozen", L"table"), MTH(L"maxn", L"table"), MTH(L"move", L"table"), MTH(L"pack", L"table"),
    MTH(L"pairs", L"table"), MTH(L"remove", L"table"), MTH(L"sort", L"table"), MTH(L"unpack", L"table"),
    MTH(L"clear", L"table"), MTH(L"clone", L"table"),
};
static const CompEntry g_members_coroutine[] = {
    MTH(L"create", L"coroutine"), MTH(L"isyieldable", L"coroutine"), MTH(L"resume", L"coroutine"),
    MTH(L"running", L"coroutine"), MTH(L"status", L"coroutine"), MTH(L"wrap", L"coroutine"),
    MTH(L"yield", L"coroutine"), MTH(L"close", L"coroutine"),
};
static const CompEntry g_members_buffer[] = {
    MTH(L"copy", L"buffer"), MTH(L"create", L"buffer"), MTH(L"fromstring", L"buffer"), MTH(L"len", L"buffer"),
    MTH(L"readstring", L"buffer"), MTH(L"readu8", L"buffer"), MTH(L"writeu8", L"buffer"),
    MTH(L"readi8", L"buffer"), MTH(L"writei8", L"buffer"), MTH(L"readu16", L"buffer"),
    MTH(L"writeu16", L"buffer"), MTH(L"readi16", L"buffer"), MTH(L"writei16", L"buffer"),
    MTH(L"readu32", L"buffer"), MTH(L"writeu32", L"buffer"), MTH(L"readi32", L"buffer"),
    MTH(L"writei32", L"buffer"), MTH(L"readf32", L"buffer"), MTH(L"writef32", L"buffer"),
    MTH(L"readf64", L"buffer"), MTH(L"writef64", L"buffer"), MTH(L"fill", L"buffer"), MTH(L"tostring", L"buffer"),
    MTH(L"overwrite", L"buffer"),
};
static const CompEntry g_members_vector[] = {
    MTH(L"create", L"vector"), MTH(L"angle", L"vector"), MTH(L"cross", L"vector"), MTH(L"dot", L"vector"),
    MTH(L"magnitude", L"vector"), MTH(L"normalize", L"vector"), MTH(L"max", L"vector"), MTH(L"min", L"vector"),
    MTH(L"floor", L"vector"), MTH(L"sign", L"vector"), MTH(L"clamp", L"vector"),
};
static const CompEntry g_members_utf8[] = {
    MTH(L"char", L"utf8"), MTH(L"codepoint", L"utf8"), MTH(L"codes", L"utf8"), MTH(L"len", L"utf8"),
    MTH(L"offset", L"utf8"), MTH(L"nfcnormalize", L"utf8"), MTH(L"nfdnormalize", L"utf8"),
};
static const CompEntry g_members_bit32[] = {
    MTH(L"arshift", L"bit32"), MTH(L"band", L"bit32"), MTH(L"bnot", L"bit32"), MTH(L"bor", L"bit32"),
    MTH(L"btest", L"bit32"), MTH(L"bxor", L"bit32"), MTH(L"extract", L"bit32"), MTH(L"lrotate", L"bit32"),
    MTH(L"lshift", L"bit32"), MTH(L"replace", L"bit32"), MTH(L"rrotate", L"bit32"), MTH(L"rshift", L"bit32"),
    MTH(L"countlz", L"bit32"), MTH(L"countrz", L"bit32"), MTH(L"byteswap", L"bit32"),
};
static const CompEntry g_members_os[] = {
    MTH(L"clock", L"os"), MTH(L"time", L"os"), MTH(L"difftime", L"os"), MTH(L"date", L"os"), MTH(L"freeze", L"os"),
};
static const CompEntry g_members_debug[] = {
    MTH(L"getinfo", L"debug"), MTH(L"traceback", L"debug"), MTH(L"getconstant", L"debug"),
    MTH(L"setconstant", L"debug"), MTH(L"getupvalues", L"debug"), MTH(L"setupvalue", L"debug"),
    MTH(L"getstack", L"debug"), MTH(L"info", L"debug"), MTH(L"profilebegin", L"debug"),
    MTH(L"profilend", L"debug"), MTH(L"loadmodule", L"debug"),
};

// ---------------------------------------------------------------------------
// Member tables: Roblox datatypes
// ---------------------------------------------------------------------------
static const CompEntry g_members_vector3[] = {
    CTOR(L"Vector3", L"Vector3"),
    {L"Vector3.zero", L"Vector3.zero", L"Vector3", COMP_KIND_PROPERTY},
    {L"Vector3.one", L"Vector3.one", L"Vector3", COMP_KIND_PROPERTY},
    {L"Vector3.xAxis", L"Vector3.xAxis", L"Vector3", COMP_KIND_PROPERTY},
    {L"Vector3.yAxis", L"Vector3.yAxis", L"Vector3", COMP_KIND_PROPERTY},
    {L"Vector3.zAxis", L"Vector3.zAxis", L"Vector3", COMP_KIND_PROPERTY},
    PRP(L"X", L"Vector3"), PRP(L"Y", L"Vector3"), PRP(L"Z", L"Vector3"),
    PRP(L"Magnitude", L"Vector3"), PRP(L"Unit", L"Vector3"),
    MTH(L"Dot", L"Vector3"), MTH(L"Cross", L"Vector3"), MTH(L"Angle", L"Vector3"),
    MTH(L"Lerp", L"Vector3"), MTH(L"FuzzyEq", L"Vector3"), MTH(L"Min", L"Vector3"), MTH(L"Max", L"Vector3"),
};
static const CompEntry g_members_vector2[] = {
    CTOR(L"Vector2", L"Vector2"),
    {L"Vector2.zero", L"Vector2.zero", L"Vector2", COMP_KIND_PROPERTY},
    {L"Vector2.one", L"Vector2.one", L"Vector2", COMP_KIND_PROPERTY},
    {L"Vector2.xAxis", L"Vector2.xAxis", L"Vector2", COMP_KIND_PROPERTY},
    {L"Vector2.yAxis", L"Vector2.yAxis", L"Vector2", COMP_KIND_PROPERTY},
    PRP(L"X", L"Vector2"), PRP(L"Y", L"Vector2"), PRP(L"Magnitude", L"Vector2"), PRP(L"Unit", L"Vector2"),
    MTH(L"Dot", L"Vector2"), MTH(L"Cross", L"Vector2"), MTH(L"Angle", L"Vector2"), MTH(L"Lerp", L"Vector2"),
};
static const CompEntry g_members_cframe[] = {
    CTOR(L"CFrame", L"CFrame"),
    {L"CFrame.identity", L"CFrame.identity", L"CFrame", COMP_KIND_PROPERTY},
    MTH(L"Angles", L"CFrame"), MTH(L"fromEulerAnglesXYZ", L"CFrame"), MTH(L"fromEulerAnglesYXZ", L"CFrame"),
    MTH(L"fromMatrix", L"CFrame"), MTH(L"lookAt", L"CFrame"), MTH(L"fromOrientation", L"CFrame"),
    PRP(L"Position", L"CFrame"), PRP(L"Rotation", L"CFrame"), PRP(L"components", L"CFrame"),
    PRP(L"LookVector", L"CFrame"), PRP(L"RightVector", L"CFrame"), PRP(L"UpVector", L"CFrame"),
    PRP(L"XVector", L"CFrame"), PRP(L"YVector", L"CFrame"), PRP(L"ZVector", L"CFrame"),
    MTH(L"ToWorldSpace", L"CFrame"), MTH(L"ToObjectSpace", L"CFrame"), MTH(L"PointToWorldSpace", L"CFrame"),
    MTH(L"PointToObjectSpace", L"CFrame"), MTH(L"VectorToWorldSpace", L"CFrame"),
    MTH(L"VectorToObjectSpace", L"CFrame"), MTH(L"Inverse", L"CFrame"), MTH(L"Lerp", L"CFrame"),
    MTH(L"GetComponents", L"CFrame"),
};
static const CompEntry g_members_color3[] = {
    CTOR(L"Color3", L"Color3"),
    MTH(L"fromRGB", L"Color3"), MTH(L"fromHSV", L"Color3"), MTH(L"fromHex", L"Color3"),
    MTH(L"fromColor3", L"Color3"), MTH(L"fromRed", L"Color3"), MTH(L"fromGreen", L"Color3"),
    MTH(L"fromBlue", L"Color3"),
    PRP(L"R", L"Color3"), PRP(L"G", L"Color3"), PRP(L"B", L"Color3"),
    MTH(L"ToHSV", L"Color3"), MTH(L"ToHex", L"Color3"), MTH(L"Lerp", L"Color3"),
};
static const CompEntry g_members_udim2[] = {
    CTOR(L"UDim2", L"UDim2"),
    MTH(L"fromScale", L"UDim2"), MTH(L"fromOffset", L"UDim2"),
    PRP(L"X", L"UDim2"), PRP(L"Y", L"UDim2"),
    MTH(L"ToScale", L"UDim2"), MTH(L"Lerp", L"UDim2"),
};
static const CompEntry g_members_udim[] = {
    CTOR(L"UDim", L"UDim"),
    MTH(L"fromScale", L"UDim"), MTH(L"fromOffset", L"UDim"),
    PRP(L"Scale", L"UDim"), PRP(L"Offset", L"UDim"), MTH(L"Lerp", L"UDim"),
};
static const CompEntry g_members_random[] = {
    CTOR(L"Random", L"Random"),
    MTH(L"NextNumber", L"Random"), MTH(L"NextInteger", L"Random"), MTH(L"Shuffle", L"Random"),
};
static const CompEntry g_members_brickcolor[] = {
    CTOR(L"BrickColor", L"BrickColor"),
    PRP(L"Number", L"BrickColor"), PRP(L"Name", L"BrickColor"), PRP(L"Color", L"BrickColor"),
    MTH(L"new", L"BrickColor"), MTH(L"Random", L"BrickColor"), MTH(L"Black", L"BrickColor"),
    MTH(L"White", L"BrickColor"), MTH(L"ReddishBrown", L"BrickColor"),
};
static const CompEntry g_members_instance_new[] = {
    MTH(L"new", L"Instance"),
};
static const CompEntry g_members_datetimes[] = {
    {L"DateTime.now(", L"DateTime.now", L"DateTime", COMP_KIND_CLASS},
    MTH(L"fromUniversalTime", L"DateTime"), MTH(L"fromUnixTimestamp", L"DateTime"),
    MTH(L"fromIsoDate", L"DateTime"),
    PRP(L"Year", L"DateTime"), PRP(L"Month", L"DateTime"), PRP(L"Day", L"DateTime"), PRP(L"Hour", L"DateTime"),
    PRP(L"Minute", L"DateTime"), PRP(L"Second", L"DateTime"), MTH(L"ToUniversalTime", L"DateTime"),
    MTH(L"ToLocalTime", L"DateTime"), MTH(L"ToIsoDate", L"DateTime"), MTH(L"FormatLocalTime", L"DateTime"),
    MTH(L"FormatUniversalTime", L"DateTime"),
};

// ---------------------------------------------------------------------------
// Member tables: generic Instance (the base every Instance inherits)
// ---------------------------------------------------------------------------
static const CompEntry g_members_instance[] = {
    MTH(L"Clone", L"Instance"), MTH(L"Destroy", L"Instance"), MTH(L"GetChildren", L"Instance"),
    MTH(L"GetDescendants", L"Instance"), MTH(L"FindFirstChild", L"Instance"),
    MTH(L"FindFirstAncestor", L"Instance"), MTH(L"FindFirstChildOfClass", L"Instance"),
    MTH(L"FindFirstAncestorOfClass", L"Instance"), MTH(L"FindFirstChildWhichIsA", L"Instance"),
    MTH(L"WaitForChild", L"Instance"), MTH(L"IsA", L"Instance"), MTH(L"IsDescendantOf", L"Instance"),
    MTH(L"IsAncestorOf", L"Instance"), MTH(L"GetAttribute", L"Instance"), MTH(L"SetAttribute", L"Instance"),
    MTH(L"GetAttributes", L"Instance"), MTH(L"GetService", L"Instance"), MTH(L"HttpGet", L"Instance"),
    MTH(L"HttpGetAsync", L"Instance"), MTH(L"HttpPost", L"Instance"), MTH(L"GetObjects", L"Instance"),
    MTH(L"GetPropertyChangedSignal", L"Instance"), MTH(L"GetMouse", L"Instance"),
    MTH(L"MoveTo", L"Instance"), MTH(L"BreakJoints", L"Instance"), MTH(L"ClearAllChildren", L"Instance"),
    MTH(L"GetConnectedParts", L"Instance"), MTH(L"GetFullName", L"Instance"), MTH(L"GetDebugId", L"Instance"),
    MTH(L"GetPivot", L"Instance"), MTH(L"PivotTo", L"Instance"), MTH(L"GetRole", L"Instance"),
    MTH(L"Fire", L"Instance"), MTH(L"IsClone", L"Instance"), MTH(L"GetTouchingParts", L"Instance"),
    MTH(L"HasTag", L"Instance"), MTH(L"RemoveTag", L"Instance"), MTH(L"AddTag", L"Instance"),
    MTH(L"GetTags", L"Instance"), MTH(L"ToString", L"Instance"),
    PRP(L"Name", L"Instance"), PRP(L"ClassName", L"Instance"), PRP(L"Parent", L"Instance"),
    PRP(L"Archivable", L"Instance"), PRP(L"PrimaryPart", L"Instance"), PRP(L"UniqueId", L"Instance"),
};

// ---------------------------------------------------------------------------
// Member tables: DataModel (game / workspace)
// ---------------------------------------------------------------------------
static const CompEntry g_members_datamodel[] = {
    MTH(L"GetService", L"DataModel"), MTH(L"WaitForChild", L"DataModel"), MTH(L"GetObjects", L"DataModel"),
    MTH(L"GetMouse", L"DataModel"), MTH(L"HttpGet", L"DataModel"), MTH(L"HttpPost", L"DataModel"),
    MTH(L"GetRobloxEnvironment", L"DataModel"), MTH(L"Shutdown", L"DataModel"),
    PRP(L"PlaceId", L"DataModel"), PRP(L"JobId", L"DataModel"), PRP(L"GameId", L"DataModel"),
    PRP(L"CreatorId", L"DataModel"), PRP(L"CreatorType", L"DataModel"), PRP(L"Workspace", L"DataModel"),
    PRP(L"Players", L"DataModel"), PRP(L"Lighting", L"DataModel"), PRP(L"ReplicatedStorage", L"DataModel"),
    PRP(L"ServerStorage", L"DataModel"), PRP(L"ServerScriptService", L"DataModel"),
    PRP(L"StarterGui", L"DataModel"), PRP(L"StarterPack", L"DataModel"), PRP(L"StarterPlayer", L"DataModel"),
    PRP(L"TeamService", L"DataModel"), PRP(L"SoundService", L"DataModel"), PRP(L"TweenService", L"DataModel"),
    PRP(L"RunService", L"DataModel"), PRP(L"UserInputService", L"DataModel"),
    PRP(L"MarketplaceService", L"DataModel"), PRP(L"TeleportService", L"DataModel"),
    PRP(L"HttpService", L"DataModel"), PRP(L"CoreGui", L"DataModel"), PRP(L"CurrentCamera", L"DataModel"),
    PRP(L"Gravity", L"DataModel"), PRP(L"ClockTime", L"DataModel"), PRP(L"ContentId", L"DataModel"),
};

// ---------------------------------------------------------------------------
// Member tables: common Instance classes (merged over generic Instance)
// ---------------------------------------------------------------------------
static const CompEntry g_members_player[] = {
    PRP(L"UserId", L"Player"), PRP(L"DisplayName", L"Player"), PRP(L"Character", L"Player"),
    PRP(L"Neutral", L"Player"), PRP(L"Team", L"Player"), PRP(L"TeamColor", L"Player"),
    PRP(L"AccountAge", L"Player"), PRP(L"MembershipType", L"Player"), PRP(L"CameraMode", L"Player"),
    PRP(L"CameraMinZoomDistance", L"Player"), PRP(L"CameraMaxZoomDistance", L"Player"),
    PRP(L"MaxZoomDistance", L"Player"), PRP(L"MinZoomDistance", L"Player"),
    PRP(L"DevTouchCameraMovementMode", L"Player"), PRP(L"GamepadCameraSensitivity", L"Player"),
    MTH(L"Kick", L"Player"), MTH(L"GetMouse", L"Player"), MTH(L"LoadCharacter", L"Player"),
    MTH(L"IsEquipped", L"Player"), MTH(L"GetRole", L"Player"), MTH(L"GetFriendsCount", L"Player"),
};
static const CompEntry g_members_humanoid[] = {
    PRP(L"Health", L"Humanoid"), PRP(L"MaxHealth", L"Humanoid"), PRP(L"WalkSpeed", L"Humanoid"),
    PRP(L"JumpPower", L"Humanoid"), PRP(L"JumpHeight", L"Humanoid"), PRP(L"HipHeight", L"Humanoid"),
    PRP(L"Sit", L"Humanoid"), PRP(L"PlatformStand", L"Humanoid"), PRP(L"AutoJumpEnabled", L"Humanoid"),
    PRP(L"UseJumpPower", L"Humanoid"), PRP(L"RigType", L"Humanoid"), PRP(L"DisplayDistanceType", L"Humanoid"),
    PRP(L"HealthDisplayType", L"Humanoid"), PRP(L"NameDisplayDistance", L"Humanoid"),
    PRP(L"NameOcclusion", L"Humanoid"), PRP(L"MaxSlopeAngle", L"Humanoid"),
    PRP(L"FloorMaterial", L"Humanoid"), PRP(L"MoveDirection", L"Humanoid"), PRP(L"RootPart", L"Humanoid"),
    PRP(L"RequireRig", L"Humanoid"), PRP(L"ScalarMass", L"Humanoid"), PRP(L"BreakJointsOnDeath", L"Humanoid"),
    MTH(L"MoveTo", L"Humanoid"), MTH(L"Move", L"Humanoid"), MTH(L"ChangeState", L"Humanoid"),
    MTH(L"TakeDamage", L"Humanoid"), MTH(L"GetState", L"Humanoid"), MTH(L"GetPlayingAnimationTracks", L"Humanoid"),
    MTH(L"LoadAnimation", L"Humanoid"), MTH(L"EvaluateStateMachine", L"Humanoid"),
    MTH(L"GetAppliedDescription", L"Humanoid"), MTH(L"GetDeadline", L"Humanoid"), MTH(L"Jump", L"Humanoid"),
};
static const CompEntry g_members_basepart[] = {
    PRP(L"Position", L"BasePart"), PRP(L"Size", L"BasePart"), PRP(L"Rotation", L"BasePart"),
    PRP(L"CFrame", L"BasePart"), PRP(L"Velocity", L"BasePart"), PRP(L"AssemblyVelocity", L"BasePart"),
    PRP(L"AssemblyAngularVelocity", L"BasePart"), PRP(L"RotVelocity", L"BasePart"),
    PRP(L"Transparency", L"BasePart"), PRP(L"Color", L"BasePart"), PRP(L"Material", L"BasePart"),
    PRP(L"BrickColor", L"BasePart"), PRP(L"Anchored", L"BasePart"), PRP(L"CanCollide", L"BasePart"),
    PRP(L"CanQuery", L"BasePart"), PRP(L"CanTouch", L"BasePart"), PRP(L"Locked", L"BasePart"),
    PRP(L"Mass", L"BasePart"), PRP(L"AssemblyMass", L"BasePart"), PRP(L"Reflectance", L"BasePart"),
    PRP(L"Shape", L"BasePart"), PRP(L"SpecialMesh", L"BasePart"), PRP(L"Mesh", L"BasePart"),
    PRP(L"MeshId", L"BasePart"), PRP(L"TextureID", L"BasePart"), PRP(L"CollisionGroup", L"BasePart"),
    PRP(L"LocalTransparencyModifier", L"BasePart"), PRP(L"PivotOffset", L"BasePart"),
    PRP(L"RootPriority", L"BasePart"),
    MTH(L"GetPivot", L"BasePart"), MTH(L"PivotTo", L"BasePart"), MTH(L"CanCollideWith", L"BasePart"),
    MTH(L"GetConnectedParts", L"BasePart"), MTH(L"BreakJoints", L"BasePart"),
    MTH(L"GetTouchingParts", L"BasePart"), MTH(L"IsTouching", L"BasePart"),
};
static const CompEntry g_members_model[] = {
    PRP(L"PrimaryPart", L"Model"), PRP(L"WorldPivot", L"Model"),
    MTH(L"GetPivot", L"Model"), MTH(L"PivotTo", L"Model"), MTH(L"ScaleTo", L"Model"),
    MTH(L"GetExtentsSize", L"Model"), MTH(L"GetBoundingBox", L"Model"),
    MTH(L"FindFirstChildOfClass", L"Model"), MTH(L"MoveTo", L"Model"), MTH(L"GetChildren", L"Model"),
};
static const CompEntry g_members_mouse[] = {
    PRP(L"X", L"Mouse"), PRP(L"Y", L"Mouse"), PRP(L"Hit", L"Mouse"), PRP(L"Target", L"Mouse"),
    PRP(L"TargetSurface", L"Mouse"), PRP(L"UnitRay", L"Mouse"), PRP(L"Origin", L"Mouse"),
    PRP(L"Delta", L"Mouse"), PRP(L"Icon", L"Mouse"), PRP(L"ViewSizeX", L"Mouse"), PRP(L"ViewSizeY", L"Mouse"),
    MTH(L"Load", L"Mouse"), MTH(L"Reset", L"Mouse"),
};
static const CompEntry g_members_camera[] = {
    PRP(L"CFrame", L"Camera"), PRP(L"FieldOfView", L"Camera"), PRP(L"CameraType", L"Camera"),
    PRP(L"CameraSubject", L"Camera"), PRP(L"Focus", L"Camera"), PRP(L"ViewportSize", L"Camera"),
    PRP(L"HeadLocked", L"Camera"), PRP(L"DefaultPixelRender", L"Camera"), PRP(L"NearPlaneZ", L"Camera"),
    MTH(L"ScreenPointToRay", L"Camera"), MTH(L"ViewportPointToRay", L"Camera"),
    MTH(L"WorldToViewportPoint", L"Camera"), MTH(L"WorldToScreenPoint", L"Camera"),
};

// ---------------------------------------------------------------------------
// Member registry: object/class name -> table. The `instance` flag means
// "also merge the generic Instance table" (every real Instance class).
// ---------------------------------------------------------------------------
typedef struct MemberDef
{
    const wchar_t* name;
    const CompEntry* entries;
    int count;
    int instance_class;
} MemberDef;

#define DEFTAB(name, arr, inst) {name, arr, (int)(sizeof(arr) / sizeof(arr[0])), inst}

static const MemberDef g_member_registry[] = {
    DEFTAB(L"task", g_members_task, 0),
    DEFTAB(L"math", g_members_math, 0),
    DEFTAB(L"string", g_members_string, 0),
    DEFTAB(L"table", g_members_table, 0),
    DEFTAB(L"coroutine", g_members_coroutine, 0),
    DEFTAB(L"buffer", g_members_buffer, 0),
    DEFTAB(L"vector", g_members_vector, 0),
    DEFTAB(L"utf8", g_members_utf8, 0),
    DEFTAB(L"bit32", g_members_bit32, 0),
    DEFTAB(L"os", g_members_os, 0),
    DEFTAB(L"debug", g_members_debug, 0),
    DEFTAB(L"Instance", g_members_instance_new, 0),
    DEFTAB(L"Vector3", g_members_vector3, 0),
    DEFTAB(L"Vector2", g_members_vector2, 0),
    DEFTAB(L"CFrame", g_members_cframe, 0),
    DEFTAB(L"Color3", g_members_color3, 0),
    DEFTAB(L"UDim2", g_members_udim2, 0),
    DEFTAB(L"UDim", g_members_udim, 0),
    DEFTAB(L"Random", g_members_random, 0),
    DEFTAB(L"BrickColor", g_members_brickcolor, 0),
    DEFTAB(L"DateTime", g_members_datetimes, 0),
    DEFTAB(L"game", g_members_datamodel, 1),
    DEFTAB(L"workspace", g_members_datamodel, 1),
    DEFTAB(L"DataModel", g_members_datamodel, 1),
    DEFTAB(L"Instance", g_members_instance, 0), // shadowed by Instance.new above; see find order note
    DEFTAB(L"Player", g_members_player, 1),
    DEFTAB(L"player", g_members_player, 1),
    DEFTAB(L"lp", g_members_player, 1),
    DEFTAB(L"localplayer", g_members_player, 1),
    DEFTAB(L"LocalPlayer", g_members_player, 1),
    DEFTAB(L"Humanoid", g_members_humanoid, 1),
    DEFTAB(L"humanoid", g_members_humanoid, 1),
    DEFTAB(L"BasePart", g_members_basepart, 1),
    DEFTAB(L"Part", g_members_basepart, 1),
    DEFTAB(L"MeshPart", g_members_basepart, 1),
    DEFTAB(L"part", g_members_basepart, 1),
    DEFTAB(L"Model", g_members_model, 1),
    DEFTAB(L"character", g_members_model, 1),
    DEFTAB(L"char", g_members_model, 1),
    DEFTAB(L"model", g_members_model, 1),
    DEFTAB(L"Mouse", g_members_mouse, 1),
    DEFTAB(L"mouse", g_members_mouse, 1),
    DEFTAB(L"Camera", g_members_camera, 1),
    DEFTAB(L"camera", g_members_camera, 1),
};

// NOTE on the duplicate "Instance" row: lookups scan the registry once and
// keep EVERY row whose name matches (see member_find_all), so `Instance.`
// offers both `new(` and the generic Instance members.

// Fills matches[] with every registry row named `name` (duplicates such as
// the two "Instance" rows both count). Returns how many were stored.
static int member_find_all(const wchar_t* name, const MemberDef* matches[], int max_matches)
{
    int total = 0;
    if (!name || !name[0])
        return 0;
    for (size_t i = 0; i < sizeof(g_member_registry) / sizeof(g_member_registry[0]); ++i)
    {
        if (_wcsicmp(name, g_member_registry[i].name) != 0)
            continue;
        if (total < max_matches)
            matches[total] = &g_member_registry[i];
        total++;
    }
    return total < max_matches ? total : max_matches;
}

static const MemberDef* member_find(const wchar_t* name)
{
    const MemberDef* matches[1];
    return member_find_all(name, matches, 1) > 0 ? matches[0] : NULL;
}

// ---------------------------------------------------------------------------
// Matching helpers
// ---------------------------------------------------------------------------
BOOL comp_is_ident_char(wchar_t c)
{
    return (c >= L'A' && c <= L'Z') || (c >= L'a' && c <= L'z') || (c >= L'0' && c <= L'9') || c == L'_';
}

static int kind_base_score(int kind)
{
    switch (kind)
    {
    case COMP_KIND_KEYWORD:
        return 300;
    case COMP_KIND_FUNCTION:
        return 260;
    case COMP_KIND_METHOD:
    case COMP_KIND_PROPERTY:
        return 220;
    case COMP_KIND_CLASS:
    case COMP_KIND_MODULE:
        return 200;
    case COMP_KIND_SNIPPET:
        return 180;
    default:
        return 120; // variables / document words
    }
}

// -1 = no match. Prefix matches dominate; subsequence (fuzzy) is a fallback
// so typing "loc" or "plr" still surfaces "local" / "player"-style words.
static int match_score(const wchar_t* label, const wchar_t* prefix, size_t prefix_len)
{
    if (!prefix || prefix_len == 0)
        return 0;
    const size_t llen = wcslen(label);
    if (llen == 0)
        return -1;
    if (llen == prefix_len && _wcsicmp(label, prefix) == 0)
        return 9000; // exact
    if (llen >= prefix_len && _wcsnicmp(label, prefix, prefix_len) == 0)
        return 6000; // case-insensitive prefix
    // Fuzzy subsequence (case-insensitive), penalised by label length.
    size_t p = 0;
    size_t span_start = 0;
    size_t last = 0;
    for (size_t i = 0; i < llen && p < prefix_len; ++i)
    {
        wchar_t a = label[i];
        wchar_t b = prefix[p];
        if (a >= L'A' && a <= L'Z')
            a = (wchar_t)(a - L'A' + L'a');
        if (b >= L'A' && b <= L'Z')
            b = (wchar_t)(b - L'A' + L'a');
        if (a == b)
        {
            if (p == 0)
                span_start = i;
            last = i;
            p++;
        }
    }
    if (p == prefix_len)
    {
        const int span = (int)(last - span_start + 1);
        return 2000 - span * 10 - (int)(llen - prefix_len);
    }
    return -1;
}

static void add_entry(CompSuggestion* out, int* count, int max_items, const wchar_t* insert, const wchar_t* label,
                      const wchar_t* detail, int kind, const wchar_t* prefix, size_t prefix_len)
{
    if (!insert || !insert[0] || !label || !label[0] || *count >= max_items)
        return;
    const int ms = match_score(label, prefix, prefix_len);
    if (ms < 0)
        return;
    for (int i = 0; i < *count; ++i)
    {
        if (_wcsicmp(out[i].label, label) == 0)
            return; // label dedupe: catalog entries (added first) win
    }
    CompSuggestion* s = &out[(*count)++];
    wcsncpy_s(s->insert, 192, insert, _TRUNCATE);
    wcsncpy_s(s->label, 128, label, _TRUNCATE);
    wcsncpy_s(s->detail, 96, detail ? detail : L"", _TRUNCATE);
    s->kind = kind;
    s->score = kind_base_score(kind) + ms;
}

static void add_table(CompSuggestion* out, int* count, int max_items, const CompEntry* entries, int n,
                      const wchar_t* prefix, size_t prefix_len)
{
    for (int i = 0; i < n; ++i)
        add_entry(out, count, max_items, entries[i].insert, entries[i].label, entries[i].detail, entries[i].kind,
                  prefix, prefix_len);
}

static int suggestion_cmp(const void* a, const void* b)
{
    const CompSuggestion* sa = (const CompSuggestion*)a;
    const CompSuggestion* sb = (const CompSuggestion*)b;
    if (sa->score != sb->score)
        return sb->score - sa->score; // best first
    const int c = _wcsicmp(sa->label, sb->label);
    if (c != 0)
        return c;
    return sa->kind - sb->kind;
}

// ---------------------------------------------------------------------------
// Document words + class inference
// ---------------------------------------------------------------------------
static void add_document_words(CompSuggestion* out, int* count, int max_items, const wchar_t* document,
                               const wchar_t* prefix, size_t prefix_len)
{
    if (!document || prefix_len == 0)
        return;
    int i = 0;
    while (document[i] && *count < max_items)
    {
        if (comp_is_ident_char(document[i]) && !(document[i] >= L'0' && document[i] <= L'9'))
        {
            int start = i;
            while (document[i] && comp_is_ident_char(document[i]))
                i++;
            const int wlen = i - start;
            if (wlen >= 2 && wlen <= 95)
            {
                wchar_t word[96];
                wcsncpy_s(word, 96, document + start, (size_t)wlen);
                // Skip the partial word being typed itself (same length and
                // text): suggesting what was just typed is noise.
                if ((size_t)wlen == prefix_len && _wcsicmp(word, prefix) == 0)
                    continue;
                add_entry(out, count, max_items, word, word, L"", COMP_KIND_VARIABLE, prefix, prefix_len);
            }
        }
        else
        {
            i++;
        }
    }
}

static BOOL ident_boundary(const wchar_t* doc, int idx, int len)
{
    if (idx > 0 && comp_is_ident_char(doc[idx - 1]))
        return FALSE;
    if (doc[idx + len] && comp_is_ident_char(doc[idx + len]))
        return FALSE;
    return TRUE;
}

// Extracts "..." / '...' contents after position `from`; FALSE if none.
static BOOL extract_quoted(const wchar_t* doc, int from, wchar_t* out, size_t cap)
{
    int i = from;
    while (doc[i] && doc[i] != L'"' && doc[i] != L'\'')
    {
        if (doc[i] == L'\n' || doc[i] == L';')
            return FALSE;
        i++;
    }
    if (!doc[i])
        return FALSE;
    const wchar_t quote = doc[i++];
    size_t o = 0;
    while (doc[i] && doc[i] != quote && o + 1 < cap)
        out[o++] = doc[i++];
    out[o] = 0;
    return o > 0;
}

static BOOL str_contains(const wchar_t* hay, const wchar_t* needle)
{
    return hay && needle && wcsstr(hay, needle) != NULL;
}

// Finds a class for `object` from its assignment in the document.
// Handles `x = Instance.new("Part")`, `x = game:GetService("Players")`,
// `x = thing:WaitForChild("Humanoid")`, `x = ...LocalPlayer`,
// `local x: Humanoid = ...`, `x = thing:FindFirstChildOfClass("...")`.
static BOOL infer_object_class(const wchar_t* document, const wchar_t* object, wchar_t* out, size_t cap)
{
    if (!document || !object || !object[0])
        return FALSE;
    const int olen = (int)wcslen(object);
    for (int i = 0; document[i]; ++i)
    {
        if (document[i] != object[0])
            continue;
        if (wcsncmp(document + i, object, (size_t)olen) != 0)
            continue;
        if (!ident_boundary(document, i, olen))
            continue;
        int j = i + olen;
        while (document[j] == L' ' || document[j] == L'\t')
            j++;
        // Type annotation: `local h: Humanoid = ...`
        if (document[j] == L':' && document[j + 1] != L':' && !(document[j + 1] >= L'0' && document[j + 1] <= L'9'))
        {
            int k = j + 1;
            while (document[k] == L' ' || document[k] == L'\t')
                k++;
            int start = k;
            while (document[k] && comp_is_ident_char(document[k]))
                k++;
            if (k > start && (size_t)(k - start) < cap)
            {
                wchar_t name[96];
                wcsncpy_s(name, 96, document + start, (size_t)(k - start));
                if (member_find(name))
                {
                    wcsncpy_s(out, cap, name, _TRUNCATE);
                    return TRUE;
                }
            }
        }
        if (document[j] != L'=' || document[j + 1] == L'=')
            continue;
        // RHS: rest of this line.
        int eol = j;
        while (document[eol] && document[eol] != L'\n')
            eol++;
        wchar_t rhs[1024];
        const int rlen = eol - j < 1023 ? eol - j : 1023;
        wcsncpy_s(rhs, 1024, document + j, (size_t)rlen);

        wchar_t cls[128];
        cls[0] = 0;
        if (str_contains(rhs, L"LocalPlayer"))
        {
            wcsncpy_s(out, cap, L"Player", _TRUNCATE);
            return TRUE;
        }
        const wchar_t* patterns[] = {L"Instance.new(", L"GetService(", L"WaitForChild(", L"FindFirstChildOfClass(", L"FindFirstChildWhichIsA("};
        for (size_t p = 0; p < sizeof(patterns) / sizeof(patterns[0]); ++p)
        {
            const wchar_t* hit = wcsstr(rhs, patterns[p]);
            if (hit && extract_quoted(rhs, (int)(hit - rhs) + (int)wcslen(patterns[p]), cls, 128))
            {
                wcsncpy_s(out, cap, cls, _TRUNCATE);
                return TRUE;
            }
        }
    }
    return FALSE;
}

// ---------------------------------------------------------------------------
// Public API
// ---------------------------------------------------------------------------
int comp_catalog_build(const wchar_t* prefix, BOOL member, const wchar_t* object, const wchar_t* document,
                       CompSuggestion* out, int max_items)
{
    if (!out || max_items <= 0)
        return 0;
    const wchar_t* safe_prefix = prefix ? prefix : L"";
    const size_t prefix_len = wcslen(safe_prefix);
    int count = 0;

    if (member)
    {
        const MemberDef* matches[8];
        const int match_count = member_find_all(object, matches, 8);
        BOOL any_table = FALSE;
        BOOL instance_class = FALSE;
        for (int i = 0; i < match_count; ++i)
        {
            add_table(out, &count, max_items, matches[i]->entries, matches[i]->count, safe_prefix, prefix_len);
            any_table = TRUE;
            if (matches[i]->instance_class)
                instance_class = TRUE;
        }
        // Inferred class (e.g. `local part = Instance.new("Part")` then `part.`).
        wchar_t inferred[128];
        if (infer_object_class(document, object, inferred, 128))
        {
            const MemberDef* idef = member_find(inferred);
            if (idef)
            {
                add_table(out, &count, max_items, idef->entries, idef->count, safe_prefix, prefix_len);
                any_table = TRUE;
                if (idef->instance_class)
                    instance_class = TRUE;
            }
        }
        if (!any_table || instance_class)
            add_table(out, &count, max_items, g_members_instance,
                      (int)(sizeof(g_members_instance) / sizeof(g_members_instance[0])), safe_prefix, prefix_len);
        // Document identifiers still complete after a dot (locals in scope).
        add_document_words(out, &count, max_items, document, safe_prefix, prefix_len);
    }
    else
    {
        // Plain mode (also serves Ctrl+Space with an empty prefix).
        add_table(out, &count, max_items, g_keywords, (int)(sizeof(g_keywords) / sizeof(g_keywords[0])),
                  safe_prefix, prefix_len);
        add_table(out, &count, max_items, g_globals_std, (int)(sizeof(g_globals_std) / sizeof(g_globals_std[0])),
                  safe_prefix, prefix_len);
        add_table(out, &count, max_items, g_globals_classes,
                  (int)(sizeof(g_globals_classes) / sizeof(g_globals_classes[0])), safe_prefix, prefix_len);
        add_table(out, &count, max_items, g_globals_executor,
                  (int)(sizeof(g_globals_executor) / sizeof(g_globals_executor[0])), safe_prefix, prefix_len);
        add_table(out, &count, max_items, g_snippets, (int)(sizeof(g_snippets) / sizeof(g_snippets[0])),
                  safe_prefix, prefix_len);
        add_document_words(out, &count, max_items, document, safe_prefix, prefix_len);
    }

    if (count > 1)
        qsort(out, (size_t)count, sizeof(CompSuggestion), suggestion_cmp);
    return count;
}
