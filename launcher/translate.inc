// --- community translations (1 Dec 2026) -----------------------------------------------------------------------------
// User: "we do not want to do the translation ourselves. We want the community to do it." and "Russian should not be
// added, Ukrainian instead." The team ships no translation; players make and share them with the language row's buttons
// (settings_view.inc: Make a translation... / Add a translation... / Share). This file is the work behind them, without
// any window, so --translation (below) runs the same code for tests. Everything is plain files in <Turbo folder>\lang
// (l10n.h): lang\en is the English master (packed and pinned by the package: players never edit it, these tools only
// copy from it), lang\<code> is a translation, the player's own.
//
//   make    lang\<code>\ui.txt + settings.txt copied from lang\en (@language set, @font a default for zh / ja / ko) and a
//           HOW_TO_TRANSLATE.txt; the folder opens in Explorer. An existing folder is only opened.
//   add     a .zip or a folder with a ui.txt that has @language -> lang\<code>\ (the folder's name, or the zip's name, or
//           the code of the language its @language names). Replaced files are kept as .bak. Never "ru".
//   share   lang\<code>\*.txt (not HOW_TO_TRANSLATE.txt, not *.bak) -> RRTurbo_translation_<code>.zip on the Desktop.
//   update  every translation folder gets the English lines it lacks, appended under "# TODO (new in this version ...)"
//           at the end of the matching file. The translator's own lines are never rewritten or reordered.
//   percent a translation's share done: texts with a translation that differs from the English one and has the same
//           placeholders (%s %d ... in order, {1} {2} ... in any order, as l10n.h checks them), over every text in lang\en.
//
// Updates and the integrity check (pack.inc / integrity.inc): unpack() only writes the files the package carries (lang\en
// \*.txt) and never deletes anything, so a player's lang\<code> folder is neither deleted nor overwritten by an update
// (the package ships no translation); check_folder() walks the package's own file list, so extra files and folders in
// lang\ are not looked at, and lang\en is checked like every pinned file. Uninstall removes the whole folder, lang\ with
// it, as it does the settings. Zips are made and read with Windows' own tar.exe (as reshade.inc does); a zip from
// someone else is unpacked into a new temporary folder and only its top-level .txt files are copied from there.
// Self-contained on top of settings_ui.inc's helpers; included inside namespace ui.

struct TrLang { const wchar_t* code; const wchar_t* name; const wchar_t* font; };
// The languages the Make card offers: folder code, the language's own name, a face with its letters (zh / ja / ko) or "".
// No Russian (Ukrainian instead). ASCII source: the names are \u escapes.
static const TrLang TR_LANGS[] = {
    {L"de", L"Deutsch", L""},
    {L"fr", L"Fran\u00E7ais", L""},
    {L"es", L"Espa\u00F1ol", L""},
    {L"it", L"Italiano", L""},
    {L"pt_br", L"Portugu\u00EAs (Brasil)", L""},
    {L"pt_pt", L"Portugu\u00EAs (Portugal)", L""},
    {L"pl", L"Polski", L""},
    {L"cs", L"\u010Ce\u0161tina", L""},
    {L"sk", L"Sloven\u010Dina", L""},
    {L"uk", L"\u0423\u043A\u0440\u0430\u0457\u043D\u0441\u044C\u043A\u0430", L""},
    {L"bg", L"\u0411\u044A\u043B\u0433\u0430\u0440\u0441\u043A\u0438", L""},
    {L"zh_cn", L"\u7B80\u4F53\u4E2D\u6587", L"Microsoft YaHei"},
    {L"zh_tw", L"\u7E41\u9AD4\u4E2D\u6587", L"Microsoft JhengHei"},
    {L"ja", L"\u65E5\u672C\u8A9E", L"Yu Gothic"},
    {L"ko", L"\uD55C\uAD6D\uC5B4", L"Malgun Gothic"},
    {L"tr", L"T\u00FCrk\u00E7e", L""},
    {L"hu", L"Magyar", L""},
    {L"sv", L"Svenska", L""},
    {L"da", L"Dansk", L""},
    {L"no", L"Norsk", L""},
    {L"fi", L"Suomi", L""},
    {L"nl", L"Nederlands", L""},
    {L"el", L"\u0395\u03BB\u03BB\u03B7\u03BD\u03B9\u03BA\u03AC", L""},
    {L"ro", L"Rom\u00E2n\u0103", L""},
    {L"hr", L"Hrvatski", L""},
    {L"ca", L"Catal\u00E0", L""},
    {L"id", L"Bahasa Indonesia", L""},
    {L"vi", L"Ti\u1EBFng Vi\u1EC7t", L""},
};
static const int TR_LANG_COUNT = int(sizeof(TR_LANGS) / sizeof(TR_LANGS[0]));

static const wchar_t* const TR_TODO_MARK = L"# TODO (new in this version - translate the text after =)";
static const wchar_t* const TR_HOWTO = L"HOW_TO_TRANSLATE.txt";

static std::wstring tr_root(const std::wstring& dir) { return dir + L"\\lang"; }
static bool tr_is_dir(const std::wstring& p) {
    DWORD a = GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}
static bool tr_ends(const std::wstring& s, const wchar_t* suffix) {
    size_t n = wcslen(suffix);
    return s.size() >= n && _wcsicmp(s.c_str() + s.size() - n, suffix) == 0;
}
// the entries of a folder (dirs = folders, else files; reparse points never), sorted
static std::vector<std::wstring> tr_entries(const std::wstring& dir, bool dirs) {
    std::vector<std::wstring> out;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((dir + L"\\*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return out;
    do {
        if (fd.cFileName[0] == L'.' && (!fd.cFileName[1] || (fd.cFileName[1] == L'.' && !fd.cFileName[2]))) continue;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) continue;
        if (bool(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == dirs) out.push_back(fd.cFileName);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    std::sort(out.begin(), out.end());
    return out;
}
static bool tr_write_file(const std::wstring& path, const std::string& data) {
    std::wstring tmp = path + L".new";
    FILE* f = nullptr;
    if (_wfopen_s(&f, tmp.c_str(), L"wb") != 0 || !f) return false;
    bool ok = fwrite(data.data(), 1, data.size(), f) == data.size();
    ok = fclose(f) == 0 && ok;
    if (!ok || !MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) { DeleteFileW(tmp.c_str()); return false; }
    return true;
}
static std::vector<std::string> tr_lines(const std::string& s) {
    std::vector<std::string> v;
    size_t i = 0;
    for (size_t j; (j = s.find('\n', i)) != std::string::npos; i = j + 1)
        v.push_back(s.substr(i, j - i - (j > i && s[j - 1] == '\r' ? 1 : 0)));
    if (i < s.size()) v.push_back(s.substr(i));
    return v;
}
// "1a2b3c4d = text" -> the id in lower case; "" for every other line
static std::string tr_line_id(const std::string& l) {
    size_t i = 0;
    while (i < l.size() && (l[i] == ' ' || l[i] == '\t')) i++;
    if (i + 8 > l.size()) return "";
    std::string id;
    for (size_t k = 0; k < 8; k++) {
        char c = l[i + k];
        if (!isxdigit(static_cast<unsigned char>(c))) return "";
        id += char(tolower(static_cast<unsigned char>(c)));
    }
    size_t j = i + 8;
    while (j < l.size() && (l[j] == ' ' || l[j] == '\t')) j++;
    return j < l.size() && l[j] == '=' ? id : "";
}
static bool tr_valid_code(const std::wstring& c) {
    if (c.size() < 2 || c.size() > 12 || !(c[0] >= L'a' && c[0] <= L'z')) return false;
    for (wchar_t ch : c) if (!((ch >= L'a' && ch <= L'z') || (ch >= L'0' && ch <= L'9') || ch == L'_')) return false;
    return true;
}
static const TrLang* tr_lang_of_code(const std::wstring& code) {
    for (int i = 0; i < TR_LANG_COUNT; i++) if (code == TR_LANGS[i].code) return &TR_LANGS[i];
    return nullptr;
}
// the list entry for the Windows language of this PC (de-DE -> de, pt-BR -> pt_br, zh-Hant-TW -> zh_tw); -1 = none
// (English, Russian and everything not in the list)
static int tr_guess_lang() {
    wchar_t loc[LOCALE_NAME_MAX_LENGTH] = {};
    if (!GetUserDefaultLocaleName(loc, LOCALE_NAME_MAX_LENGTH)) return -1;
    std::wstring c = lower(loc);
    for (auto& ch : c) if (ch == L'-') ch = L'_';
    if (c.compare(0, 7, L"zh_hans") == 0 || c == L"zh_sg") c = L"zh_cn";
    if (c.compare(0, 7, L"zh_hant") == 0 || c == L"zh_hk" || c == L"zh_mo") c = L"zh_tw";
    if (c.compare(0, 2, L"nb") == 0 || c.compare(0, 2, L"nn") == 0) c = L"no";
    const std::wstring base = c.substr(0, c.find(L'_'));
    if (base == L"en") return -1;
    if (base == L"ru") c = L"uk";   // a Russian Windows: Ukrainian is preselected
    for (int i = 0; i < TR_LANG_COUNT; i++) if (c == TR_LANGS[i].code) return i;
    for (int i = 0; i < TR_LANG_COUNT; i++) {
        std::wstring k = TR_LANGS[i].code;
        if (k.substr(0, k.find(L'_')) == base) return i;
    }
    return -1;
}

// ---- progress
struct TrStats { int total = 0, done = 0, bad = 0; bool ok = false; int percent() const { return total ? done * 100 / total : 0; } };
static TrStats tr_stats(const l10n::Table* en, const std::wstring& dir, const std::wstring& code) {
    TrStats st;
    if (!en) return st;
    l10n::Table* t = l10n::read_folder(tr_root(dir), code);
    if (!t) return st;
    st.ok = true;
    for (auto& kv : en->text) {
        st.total++;
        auto it = t->text.find(kv.first);
        if (it == t->text.end() || it->second.w.empty() || it->second.w == kv.second.w) continue;   // not translated (yet)
        if (l10n::marks(kv.second.w.c_str()) != l10n::marks(it->second.w.c_str())) { st.bad++; continue; }   // shows in English
        st.done++;
    }
    delete t;
    return st;
}

// ---- update: the English lines a translation lacks, appended as a TODO block
static int tr_update_folder(const std::wstring& dir, const std::wstring& code) {
    if (code.empty() || _wcsicmp(code.c_str(), L"en") == 0 || l10n::blocked_code(code)) return 0;
    const std::wstring root = tr_root(dir), folder = root + L"\\" + code;
    std::set<std::string> have;   // every id any file of the folder has (even an empty text: the translator left it)
    for (auto& f : tr_entries(folder, false)) {
        if (!tr_ends(f, L".txt") || _wcsicmp(f.c_str(), TR_HOWTO) == 0) continue;
        std::string s;
        if (read_bytes(folder + L"\\" + f, s))
            for (auto& l : tr_lines(s)) { std::string id = tr_line_id(l); if (!id.empty()) have.insert(id); }
    }
    int added = 0;
    for (const wchar_t* name : {L"ui.txt", L"settings.txt"}) {
        std::string mine, en;
        if (!read_bytes(folder + L"\\" + name, mine) || !read_bytes(root + L"\\en\\" + name, en)) continue;
        std::vector<std::string> add;
        for (auto& l : tr_lines(en)) {
            std::string id = tr_line_id(l);
            if (!id.empty() && !have.count(id)) { add.push_back(l); have.insert(id); }
        }
        if (add.empty()) continue;
        const std::string nl = mine.find("\r\n") != std::string::npos || mine.find('\n') == std::string::npos ? "\r\n" : "\n";
        const std::string mark = narrow(TR_TODO_MARK);
        std::string tail;
        if (!mine.empty() && mine.back() != '\n') tail += nl;
        if (mine.find(mark) == std::string::npos) tail += nl + mark + nl;
        for (auto& l : add) tail += l + nl;
        if (tr_write_file(folder + L"\\" + name, mine + tail)) added += int(add.size());
    }
    return added;
}
// every translation folder (not en, not a blocked one); the number of lines added in all
static int tr_update_all(const std::wstring& dir) {
    int n = 0;
    for (auto& c : tr_entries(tr_root(dir), true)) n += tr_update_folder(dir, lower(c));
    return n;
}
// at the launcher's start: the TODO blocks, and a note of every folder that is left out (a Russian one)
static void tr_startup(const std::wstring& dir) {
    tr_update_all(dir);
    l10n::ignored().clear();
    l10n::list(dir);
    const std::wstring log = tr_root(dir) + L"\\ignored.log";
    if (l10n::ignored().empty()) { DeleteFileW(log.c_str()); return; }
    std::string s;
    for (auto& c : l10n::ignored()) s += "ignored: lang\\" + narrow(c) + " (a Russian translation is never used or listed)\r\n";
    tr_write_file(log, s);
}

// ---- tar.exe
static bool tr_tar(const std::wstring& args, const std::wstring& cwd, DWORD& code) {
    wchar_t sys[MAX_PATH] = {};
    GetSystemDirectoryW(sys, MAX_PATH);
    std::wstring cmd = L"\"" + std::wstring(sys) + L"\\tar.exe\" " + args;
    STARTUPINFOW si{sizeof si};
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, &cmd[0], nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, cwd.empty() ? nullptr : cwd.c_str(), &si, &pi))
        return false;
    code = 1;
    if (WaitForSingleObject(pi.hProcess, 60000) == WAIT_TIMEOUT) { TerminateProcess(pi.hProcess, 1); WaitForSingleObject(pi.hProcess, 5000); }
    else GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}
static void tr_delete_tree(const std::wstring& path) {
    if (path.size() < 8 || !tr_is_dir(path)) return;
    std::wstring from = path + std::wstring(2, L'\0');
    SHFILEOPSTRUCTW op{};
    op.wFunc = FO_DELETE;
    op.pFrom = from.c_str();
    op.fFlags = FOF_NO_UI;
    SHFileOperationW(&op);
}

// ---- make
static std::string tr_howto(const TrLang& l) {
    const std::string name = narrow(l.name), code = narrow(l.code);
    std::string s =
        "HOW TO TRANSLATE RR TURBO INTO " + name + "\r\n"
        "\r\n"
        "This folder (lang\\" + code + ") has two files: ui.txt (the launcher and the game panels) and settings.txt (the\r\n"
        "settings window). Open them in a text editor that saves UTF-8 (Notepad does).\r\n"
        "\r\n"
        "Each line looks like this:   1a2b3c4d = Save\r\n"
        "  - Translate the text after \"= \". Leave the 8 letters and digits before it as they are.\r\n"
        "  - Keep %s %d %u %.1f ... in the same order. A number or a name goes there.\r\n"
        "  - Keep {1} {2} ... as they are. They may stand in any order in your sentence.\r\n"
        "  - Keep \\n (a new line) and \\t (a tab).\r\n"
        "  - Keep a space at the start or the end of a text if the English one has it.\r\n"
        "  - A line that is empty, or missing, shows the English text. So does a line whose %s %d {1} marks differ.\r\n"
        "  - Lines that start with # are notes. The line @language is the name shown in the launcher's list.\r\n"
        "  - After an update, the new English texts are added at the end of each file under \"# TODO\". Translate them\r\n"
        "    there; your own lines are never changed.\r\n"
        "\r\n"
        "To try it: in the launcher open My settings, find the language row (Launcher group), click your language\r\n"
        "and press Save. The game uses it at its next start. The language's button shows how much is done.\r\n"
        "\r\n"
        "To share it: press Share on the language row. It makes RRTurbo_translation_" + code + ".zip on your Desktop.\r\n"
        "Send that file to anyone. They press \"Add a translation...\" on the same row and pick it.\r\n";
    return s;
}
// "" = the folder is there (made now, or from before: existed); else why not
static std::wstring tr_make(const std::wstring& dir, const TrLang& l, bool& existed) {
    const std::wstring root = tr_root(dir), folder = root + L"\\" + l.code;
    existed = tr_is_dir(folder);
    if (existed) return L"";
    std::string ui;
    if (!read_bytes(root + L"\\en\\ui.txt", ui)) return TR(L"lang\\en is missing in this copy, so a translation cannot be made from it.");
    CreateDirectoryW(root.c_str(), nullptr);
    if (!CreateDirectoryW(folder.c_str(), nullptr)) return TRF(L"Could not make {1}.", folder);
    for (const wchar_t* name : {L"ui.txt", L"settings.txt"}) {
        std::string src;
        if (!read_bytes(root + L"\\en\\" + name, src)) continue;
        std::string out;
        for (auto& line : tr_lines(src)) {
            if (line.compare(0, 9, "@language") == 0) out += "@language = " + narrow(l.name);
            else if (line.compare(0, 5, "@font") == 0) out += "@font = " + narrow(l.font);
            else if (line.find("Made by turbo/l10n/l10n.py") != std::string::npos)
                out += "# Translation (" + narrow(l.code) + "), made in the launcher from lang\\en.";
            else out += line;
            out += "\r\n";
        }
        if (!tr_write_file(folder + L"\\" + name, out)) return TRF(L"Could not write {1}.", folder + L"\\" + name);
    }
    tr_write_file(folder + L"\\" + TR_HOWTO, tr_howto(l));
    return L"";
}

// ---- add
struct TrStaged {
    std::wstring tmp;     // a temporary folder to delete afterwards ("" = none: a folder was picked)
    std::wstring root;    // the folder that holds ui.txt
    std::wstring code, name, err;
};
static std::wstring tr_leaf(const std::wstring& p) {
    std::wstring s = p;
    while (!s.empty() && (s.back() == L'\\' || s.back() == L'/')) s.pop_back();
    return s.substr(s.find_last_of(L"\\/") + 1);
}
// the first folder (the folder itself, then below it, three deep) with a ui.txt that is not a folder called "en"
static std::wstring tr_find_ui(const std::wstring& dir, int depth) {
    if (depth == 0 && exists(dir + L"\\ui.txt")) return dir;
    if (depth >= 3) return L"";
    for (auto& d : tr_entries(dir, true)) {
        if (_wcsicmp(d.c_str(), L"en") == 0) continue;
        std::wstring sub = dir + L"\\" + d;
        if (exists(sub + L"\\ui.txt")) return sub;
        std::wstring deeper = tr_find_ui(sub, depth + 1);
        if (!deeper.empty()) return deeper;
    }
    return L"";
}
static TrStaged tr_stage(const std::wstring& src) {
    TrStaged st;
    DWORD a = GetFileAttributesW(src.c_str());
    if (a == INVALID_FILE_ATTRIBUTES) { st.err = TRF(L"{1} was not found.", src); return st; }
    std::wstring scan = src;
    if (!(a & FILE_ATTRIBUTE_DIRECTORY)) {
        if (!tr_ends(src, L".zip")) { st.err = TR(L"Pick a .zip file or a folder."); return st; }
        wchar_t tmp[MAX_PATH] = {};
        GetTempPathW(MAX_PATH, tmp);
        st.tmp = std::wstring(tmp) + L"RRTurbo_translation_" + std::to_wstring(GetTickCount64());
        if (!CreateDirectoryW(st.tmp.c_str(), nullptr)) { st.tmp.clear(); st.err = TR(L"Could not make a temporary folder."); return st; }
        DWORD code = 1;
        if (!tr_tar(L"-xf \"" + src + L"\" -C \"" + st.tmp + L"\"", st.tmp, code) || code != 0) {
            tr_delete_tree(st.tmp);
            st.tmp.clear();
            st.err = TR(L"Could not open the zip.");
            return st;
        }
        scan = st.tmp;
    }
    st.root = tr_find_ui(scan, 0);
    if (st.root.empty()) { st.err = TR(L"There is no ui.txt in it, so it is not a translation."); return st; }
    l10n::Table t;
    l10n::read_into(t, st.root + L"\\ui.txt");
    st.name = t.name;
    if (st.name.empty()) { st.err = TR(L"Its ui.txt has no @language line."); return st; }
    // the code: its folder's name, else the zip's name (RRTurbo_translation_<code>.zip), else the code of the list's
    // language of that name
    std::wstring cand;
    if (st.root != scan) cand = lower(tr_leaf(st.root));
    else if (st.tmp.empty()) cand = lower(tr_leaf(src));
    else {
        cand = lower(tr_leaf(src));
        if (tr_ends(cand, L".zip")) cand.resize(cand.size() - 4);
        if (cand.compare(0, 20, L"rrturbo_translation_") == 0) cand = cand.substr(20);
    }
    if (!tr_valid_code(cand)) {
        cand.clear();
        for (int i = 0; i < TR_LANG_COUNT; i++) if (lower(TR_LANGS[i].name) == lower(st.name)) cand = TR_LANGS[i].code;
    }
    if (l10n::blocked_code(cand) || l10n::blocked_name(st.name)) {
        st.err = TR(L"A Russian translation is not added: Ukrainian is shown in its place.");
        return st;
    }
    if (cand.empty()) {
        st.err = TR(L"The language's folder name could not be told. Put the files in a folder named like de or pt_br and add that.");
        return st;
    }
    if (cand == L"en") { st.err = TR(L"lang\\en is the English text and is not replaced."); return st; }
    st.code = cand;
    return st;
}
static bool tr_exists(const std::wstring& dir, const TrStaged& st) { return tr_is_dir(tr_root(dir) + L"\\" + st.code); }
static void tr_discard(TrStaged& st) {
    if (!st.tmp.empty()) tr_delete_tree(st.tmp);
    st.tmp.clear();
}
// the staged files into lang\<code>; "" = done, else why not. A file it replaces stays as <name>.bak.
static std::wstring tr_commit(const std::wstring& dir, TrStaged& st, TrStats& stats) {
    const std::wstring root = tr_root(dir), folder = root + L"\\" + st.code;
    CreateDirectoryW(root.c_str(), nullptr);
    CreateDirectoryW(folder.c_str(), nullptr);
    if (!tr_is_dir(folder)) { tr_discard(st); return TRF(L"Could not make {1}.", folder); }
    int copied = 0;
    for (auto& f : tr_entries(st.root, false)) {
        if (!tr_ends(f, L".txt") || _wcsicmp(f.c_str(), TR_HOWTO) == 0 || f.find_first_of(L"<>:\"|?*") != std::wstring::npos) continue;
        WIN32_FILE_ATTRIBUTE_DATA ad{};
        if (!GetFileAttributesExW((st.root + L"\\" + f).c_str(), GetFileExInfoStandard, &ad) || ad.nFileSizeHigh || ad.nFileSizeLow > (8u << 20)) continue;
        const std::wstring to = folder + L"\\" + f;
        if (exists(to)) MoveFileExW(to.c_str(), (to + L".bak").c_str(), MOVEFILE_REPLACE_EXISTING);
        if (CopyFileW((st.root + L"\\" + f).c_str(), to.c_str(), FALSE)) copied++;
    }
    tr_discard(st);
    if (!copied) return TR(L"No text file could be copied.");
    tr_update_folder(dir, st.code);
    l10n::Table* en = l10n::read_folder(root, L"en");
    stats = tr_stats(en, dir, st.code);
    delete en;
    return L"";
}
static std::wstring tr_report(const TrStaged& st, const TrStats& s) {
    std::wstring m = TRF(L"Added lang\\{1} ({2}): {3} of {4} texts are translated ({5} %).", st.code, st.name, s.done, s.total, s.percent());
    if (s.bad) m += L"\n" + TRF(L"{1} lines have placeholders that differ from the English ones; those show in English.", s.bad);
    m += L"\n\n";
    m += TR(L"To use it: pick it on the language row and press Save.");
    return m;
}

// ---- share
static std::wstring tr_desktop() {
    PWSTR p = nullptr;
    std::wstring d;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Desktop, 0, nullptr, &p)) && p) d = p;
    if (p) CoTaskMemFree(p);
    return d;
}
// lang\<code>\*.txt -> <out>\RRTurbo_translation_<code>.zip (out = the Desktop when empty); "" = done, else why not
static std::wstring tr_share(const std::wstring& dir, const std::wstring& code, std::wstring out, std::wstring& zip) {
    if (code.empty() || _wcsicmp(code.c_str(), L"en") == 0 || l10n::blocked_code(code)) return TR(L"Pick a translation first (not English or Windows).");
    const std::wstring root = tr_root(dir);
    if (!tr_is_dir(root + L"\\" + code)) return TRF(L"lang\\{1} was not found.", code);
    if (out.empty()) out = tr_desktop();
    if (out.empty() || !tr_is_dir(out)) return TR(L"The Desktop folder was not found.");
    zip = out + L"\\RRTurbo_translation_" + code + L".zip";
    std::wstring args = L"-a -cf \"" + zip + L"\" -C \"" + root + L"\"";
    int n = 0;
    for (auto& f : tr_entries(root + L"\\" + code, false)) {
        if (!tr_ends(f, L".txt") || _wcsicmp(f.c_str(), TR_HOWTO) == 0) continue;
        args += L" \"" + code + L"/" + f + L"\"";
        n++;
    }
    if (!n) return TRF(L"lang\\{1} has no text files.", code);
    DeleteFileW(zip.c_str());
    DWORD rc = 1;
    if (!tr_tar(args, root, rc) || rc != 0 || !exists(zip)) { DeleteFileW(zip.c_str()); return TR(L"Could not make the zip (Windows' tar.exe failed)."); }
    return L"";
}

// ---- --translation: the same work without the window (tests)
//   --translation list | make <code> | add <zip or folder> [replace] | share <code> [<folder>] | status | update
static int tr_cli(const std::wstring& dir, int argc, wchar_t** argv) {
    std::wstring what, a1, a2;
    for (int i = 1; i < argc; i++)
        if (_wcsicmp(argv[i], L"--translation") == 0) {
            what = i + 1 < argc ? lower(argv[i + 1]) : L"";
            a1 = i + 2 < argc ? argv[i + 2] : L"";
            a2 = i + 3 < argc ? argv[i + 3] : L"";
        }
    const std::wstring root = tr_root(dir);
    if (what == L"list") {
        for (int i = 0; i < TR_LANG_COUNT; i++) wprintf(L"  %-6s %s\n", TR_LANGS[i].code, TR_LANGS[i].name);
        wprintf(L"Windows language preselects: %s\n", tr_guess_lang() < 0 ? L"(none)" : TR_LANGS[tr_guess_lang()].code);
        return 0;
    }
    if (what == L"make") {
        const TrLang* l = tr_lang_of_code(lower(a1));
        if (!l) { wprintf(L"not in the list (--translation list)\n"); return 1; }
        bool existed = false;
        std::wstring e = tr_make(dir, *l, existed);
        if (!e.empty()) { wprintf(L"%s\n", e.c_str()); return 1; }
        wprintf(existed ? L"lang\\%s is there already\n" : L"made lang\\%s\n", l->code);
        return 0;
    }
    if (what == L"add") {
        TrStaged st = tr_stage(a1);
        if (!st.err.empty()) { tr_discard(st); wprintf(L"%s\n", st.err.c_str()); return 1; }
        if (tr_exists(dir, st) && lower(a2) != L"replace") {
            wprintf(L"lang\\%s is there already: add \"replace\" to replace it\n", st.code.c_str());
            tr_discard(st);
            return 1;
        }
        TrStats s;
        std::wstring e = tr_commit(dir, st, s);
        if (!e.empty()) { wprintf(L"%s\n", e.c_str()); return 1; }
        wprintf(L"%s\n", tr_report(st, s).c_str());
        return 0;
    }
    if (what == L"share") {
        std::wstring zip;
        std::wstring e = tr_share(dir, lower(a1), a2, zip);
        if (!e.empty()) { wprintf(L"%s\n", e.c_str()); return 1; }
        wprintf(L"%s\n", zip.c_str());
        return 0;
    }
    if (what == L"update") { wprintf(L"%d lines added\n", tr_update_all(dir)); return 0; }
    if (what == L"status") {
        l10n::Table* en = l10n::read_folder(root, L"en");
        l10n::ignored().clear();
        for (auto& l : l10n::list(dir)) {
            TrStats s = tr_stats(en, dir, l.first);
            wprintf(L"  %-8s %s: %d of %d texts (%d %%), %d with wrong placeholders\n", l.first.c_str(), l.second.c_str(), s.done, s.total, s.percent(), s.bad);
        }
        for (auto& c : l10n::ignored()) wprintf(L"  %-8s ignored (a Russian translation is never used)\n", c.c_str());
        delete en;
        return 0;
    }
    wprintf(L"--translation list | make <code> | add <zip or folder> [replace] | share <code> [<folder>] | status | update\n");
    return 1;
}
