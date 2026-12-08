// IFileOpenDialog / IFileSaveDialog, from C.
#include "filedlg.h"
#include <shobjidl.h>

static inline void defer_release_dialog(IFileDialog **p)
{
    if (*p)
        (*p)->lpVtbl->Release(*p);
}

static inline void defer_release_item(IShellItem **p)
{
    if (*p)
        (*p)->lpVtbl->Release(*p);
}

Err filedlg_run(HWND owner, const FileDialog *d, Path *out)
{
    IFileDialog *dlg DEFER(defer_release_dialog) = NULL;
    HRESULT hr = CoCreateInstance(d->kind == FD_SAVE ? &CLSID_FileSaveDialog : &CLSID_FileOpenDialog, NULL,
                                  CLSCTX_INPROC_SERVER, &IID_IFileDialog, (void **)&dlg);
    if (FAILED(hr))
        return ERR_COM;

    DWORD options = 0;
    if (FAILED(dlg->lpVtbl->GetOptions(dlg, &options)))
        return ERR_COM;
    options |= FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST;
    options |= d->kind == FD_FOLDER ? FOS_PICKFOLDERS : d->kind == FD_SAVE ? FOS_OVERWRITEPROMPT : FOS_FILEMUSTEXIST;
    if (FAILED(dlg->lpVtbl->SetOptions(dlg, options)))
        return ERR_COM;

    // The Win32 calls below want terminated copies; on the fiber's stack, as Show waits.
    BUF(title, 128);
    BUF(name, PATH_CAP);
    BUF(ext, 16);
    BUF(filter_name, 128);
    BUF(filter_spec, 64);
    buf_put(&title, d->title);
    buf_put(&name, d->default_name);
    buf_put(&ext, d->default_ext);
    buf_put(&filter_name, d->filter_name);
    buf_put(&filter_spec, d->filter_spec);
    if (buf_err(&title) != OK || buf_err(&name) != OK || buf_err(&ext) != OK || buf_err(&filter_name) != OK ||
        buf_err(&filter_spec) != OK)
        return ERR_FULL;
    if (d->title.len && FAILED(dlg->lpVtbl->SetTitle(dlg, buf_cstr(&title))))
        return ERR_COM;
    if (d->kind != FD_FOLDER) {
        if (d->filter_name.len) {
            COMDLG_FILTERSPEC spec[] = { { buf_cstr(&filter_name), buf_cstr(&filter_spec) }, { L"All files (*.*)", L"*.*" } };
            if (FAILED(dlg->lpVtbl->SetFileTypes(dlg, d->all_files ? 2 : 1, spec)) || FAILED(dlg->lpVtbl->SetFileTypeIndex(dlg, 1)))
                return ERR_COM;
        }
        if (d->default_ext.len && FAILED(dlg->lpVtbl->SetDefaultExtension(dlg, buf_cstr(&ext))))
            return ERR_COM;
        if (d->default_name.len && FAILED(dlg->lpVtbl->SetFileName(dlg, buf_cstr(&name))))
            return ERR_COM;
    }

    hr = dlg->lpVtbl->Show(dlg, owner);
    if (hr == HRESULT_FROM_WIN32(ERROR_CANCELLED))
        return ERR_CANCELLED;
    if (FAILED(hr))
        return ERR_COM;
    IShellItem *item DEFER(defer_release_item) = NULL;
    if (FAILED(dlg->lpVtbl->GetResult(dlg, &item)))
        return ERR_COM;
    PWSTR path DEFER(defer_co_free) = NULL;
    if (FAILED(item->lpVtbl->GetDisplayName(item, SIGDN_FILESYSPATH, &path)))
        return ERR_COM;
    Str chosen = str_from_win32(path, PATH_CAP);
    if (chosen.len == PATH_CAP)
        return ERR_FULL;   // longer than a Path holds
    return path_set(out, chosen);
}
