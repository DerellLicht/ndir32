//*****************************************************************
//  Copyright (c) 1998-2026 Derell Licht                       
//  FILEREAD.CPP - NDIR file-reading routines
//*****************************************************************

#include <windows.h>
#include <shlwapi.h>  //  Claude: PathMatchSpecW()
#include <stdio.h>
#include <tchar.h>
#include <algorithm>

#include "common.h"
#include "ndir32.h"
#include "conio32.h"

std::vector<ffdata> flist {};

//*************************************************************
//  Claude: exclusion filespecs from the '!' option.
//  Each is a filename pattern using '*' and '?' wildcards.
static std::vector<std::wstring> excl {};

//*************************************************************
//  Claude: add one '!' filespec to the exclusion list.
//  The spec must match the whole name: '*.cpp' is all .cpp
//  files, while '.*' is all names starting with a dot.
//  Quotes are removed, since ndir.ini lines keep them.
//*************************************************************
void update_exclusion_list(const TCHAR *fspec)
{
   std::wstring spec { fspec } ;
   spec.erase(std::remove(spec.begin(), spec.end(), L'"'), spec.end());
   if (spec.empty()) {
      return ;
   }
   excl.push_back(spec);
}

//*************************************************************
//  Claude: true if filename matches any exclusion filespec.
//  PathMatchSpec() is the standard WinAPI wildcard matcher;
//  it compares the whole name and ignores case.
//*************************************************************
// Claude:
// The middle part is a lambda: a small function with no name, written right where it's used. 
// So there are two functions, and each return belongs to its own. 
// The inner one answers "does the name match this one filespec?". 
// std::any_of calls it for each entry in excl, stopping at the first "yes". 
// The outer return passes that overall yes/no back to whoever called is_excluded. 
// (!= FALSE just turns the Windows BOOL, which is an integer, into a C++ bool.)
// 
// [&ftemp] isn't a cast. The square brackets start a lambda, and list which outside 
// variables it may use, called the capture list. 
// A lambda can't see the enclosing function's local variables unless you list them. 
// & means "by reference", so it uses the original ftemp without copying it. 
// (const std::wstring& spec) is then its ordinary parameter list.
// 
// It does the same job as this loop, which you may find easier to read:
// 
// for (const std::wstring& spec : excl) {
//    if (PathMatchSpecW(ftemp.filename.c_str(), spec.c_str())) {
//       return true;
//    }
// }
// return false;
//*************************************************************
static bool is_excluded(const ffdata& ftemp)
{
   // If you ever want to get comfortable with [Lambda functions], 
   // just read one as "a tiny function written in the spot where it's needed". 
   // [ ] is what it borrows from the surrounding code, 
   // ( ) is its parameters, and { } is its body. 
   return std::any_of(excl.begin(), excl.end(), 
      [&ftemp](const std::wstring& spec) {
         return PathMatchSpecW(ftemp.filename.c_str(), spec.c_str()) != FALSE;
      });
}

//*************************************************************
//  Claude: remove excluded entries (files and folders)
//  from the file list.
//*************************************************************
static void process_exclusions (void)
{
   if (excl.empty()) {
      return ;
   }
   flist.erase(std::remove_if(flist.begin(), flist.end(), is_excluded), flist.end());
   filecount = flist.size() ;
}

//*********************************************************************
//  delete contents of existing file list
//  If tcount == 1, there *cannot* be multiple filespecs, can there??
//*********************************************************************
void clear_existing_file_list(void)
{
   flist.clear() ;
   filecount = 0 ;
}

//*******************************************************************
//  This loops thru all files in one subdirectory,
//  calling update_filelist() to add files to the global vector.
//  This differs from read_files() in that it uses
//  the MSDOS 7.00 long-filename functions
//*******************************************************************
static void const read_long_files (std::wstring& target_path)
{
   HANDLE handle;
   ffdata *ftemp;
   WIN32_FIND_DATAW fdata ; //  long-filename file struct

   //  to deal with the reality of *.cpp matching .suppress.cppcheck ,
   //  we need to do some special handling...
   //  At top, just save copy of the extension in filespec,
   //  unless filespec ends with *
   wchar_t last_char = target_path.back();
   bool check_ext = (last_char != L'*');
   std::wstring target_ext ;
   size_t ext_len = 0 ;
   if (check_ext) {
      std::size_t found = target_path.find_last_of(L'.');
      if (found == std::string::npos) {
         check_ext = false ;
         // syslog(L"[%s] didn't find period for extension\n", target_path.c_str());
      }
      else {
         target_ext = target_path.substr(found);
         ext_len = target_ext.length();
         // syslog(L"%s ext: %s\n", target_path.c_str(), target_ext.c_str());
      }
   }
   
   handle = FindFirstFileExW(target_path.c_str(), 
      FindExInfoBasic,       // skip short-name population
      &fdata,
      FindExSearchNameMatch,
      nullptr,
      0);  // add FIND_FIRST_EX_LARGE_FETCH if you want, optional perf flag
      
   if (handle == INVALID_HANDLE_VALUE) {
      syslog(_T("FindFirstFile: %s"), get_system_message());
      return;
   }

   //  loop on find_next
   bool done = false;
   while (!done) {
      bool fn_okay ;
      if (n.show_all == 0) {
         if ((fdata.dwFileAttributes & 
            (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_SYSTEM)) != 0) {
            // fn_okay = false ;
            goto search_next_file;
         }
      }
      //  filter out directories if not requested
      if ((fdata.dwFileAttributes & FILE_ATTRIBUTE_VOLID) != 0) {
         fn_okay = false;
      }
      else if ((fdata.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != FILE_ATTRIBUTE_DIRECTORY) {
         fn_okay = true;
      }
      //  everything past here is a folder   
      else if (n.files_only != 0) {  //  "files only" flag
         fn_okay = false;
      }
      //  skip '.' and '..', but NOT .ncftp (for example)
      else if (_tcscmp(fdata.cFileName, _T("."))  == 0  ||
               _tcscmp(fdata.cFileName, _T("..")) == 0) {
         fn_okay = false;
      }
      else {
         fn_okay = true;
      }
         
      if (fn_okay) {
         // syslog(L"   [%s]\n", fdata.cFileName);
         
         //  to deal with the reality of *.cpp matching .suppress.cppcheck ,
         //  we need to do some special handling...
         //  In file search loop, compare length of this extension
         //  with length of filespec extension.
         if (check_ext) {
            // std::wstring target_ext ;
            // ext_len = target_ext.length();
            wchar_t *cExt = wcsrchr(fdata.cFileName, L'.');
            if (cExt != nullptr) {
               size_t cxlen = wcslen(cExt) ;
               if (cxlen != ext_len) {
                  // syslog(L"rejecting [%s]\n", fdata.cFileName);
                  goto search_next_file;
               }
            }
         }

         //****************************************************
         //  allocate and initialize the structure
         //****************************************************
         ftemp = &flist.emplace_back();
         // uint idx = flist.size() - 1 ;
         // ftemp = &flist[idx] ;
         filecount++;
         
         ftemp->attrib = (u16) fdata.dwFileAttributes;

         //  convert file time
         if (n.fdate_option == FDATE_LAST_ACCESS)
            ftemp->ft = fdata.ftLastAccessTime;
         else if (n.fdate_option == FDATE_CREATE_TIME)
            ftemp->ft = fdata.ftCreationTime;
         else
            ftemp->ft = fdata.ftLastWriteTime;

         //  convert file size
         u64toul iconv {};
         iconv.u[0] = fdata.nFileSizeLow;
         iconv.u[1] = fdata.nFileSizeHigh;
         ftemp->fsize = iconv.i;

         // ftemp->dirflag = ((ftemp->attrib & FILE_ATTRIBUTE_DIRECTORY) != 0) ? true : false ; // NOLINT(readability-simplify-boolean-expr)
         ftemp->dirflag = ((ftemp->attrib & FILE_ATTRIBUTE_DIRECTORY) != 0) ;
         
         //  convert Unicode filenames to UTF8
         ftemp->mb_len = _tcslen(fdata.cFileName) ;
         ftemp->filename = fdata.cFileName ;
         
         //  find and extract the file extension, if valid
         size_t ext_length = ftemp->filename.length() ;
         size_t ext_dot = ftemp->filename.find_last_of(L'.');
         if (ext_dot > 0) {
            ext_length = ext_length - ext_dot ;
         }
         else {
            ext_length = 0 ;
         }
         //  if ext_dot == npos (i.e. -1), then no extension is present
         //  if ext_dot == 0, then dot is at start of string, treat as no extension
         //  if extension length > MAX_EXT_SIZE, treat as no extension
         if (ext_dot == 0  ||  ext_dot == std::wstring::npos  ||  ext_length > MAX_EXT_SIZE) {
            ftemp->name = ftemp->filename;
            ftemp->ext = L"";
         }
         else {
            ftemp->name = ftemp->filename.substr(0, ext_dot);
            ftemp->ext  = ftemp->filename.substr(ext_dot);
         }
         if (wcscmp(ftemp->ext.c_str(), L".lnk") == 0) {
            ftemp->is_link_file = true ;
         }
         // syslog(_T("%d/%d/%d: %s: [%s].[%s]\n"), 
         //    ext_dot, ext_length, ext_length-ext_dot, ftemp->filename.c_str(), ftemp->name.c_str(), ftemp->ext.c_str());
         
         //  If Steven Bensky's short filenames are requested,
         //  generate fully-qualified filenames so I can request the short name...
         //  V2.62, 01/08/24 - short-filename support removed

         //  look up color in table
         if (n.color) {
            getcolor (ftemp);
         }
      }  //  if file is parseable...

search_next_file:
      //  search for another file
      if (FindNextFile(handle, &fdata) == 0) {
         done = 1;
      }
   }

   FindClose (handle);
}

//*********************************************************
//                 File-listing routine
//*********************************************************
void file_listing (void)
{
   //***********************************************
   //  read all files matching one filespec
   //***********************************************
   // syslog(_T("start/finish: %u:%u, %u\n"), start, finish, target.size());
   //  n
   // [55896] start/finish: 0:0, 1
   //  n . ..
   // [76988] start/finish: 0:0, 2
   // [76988] start/finish: 1:1, 2
   //  n *.cpp *.h ..
   // [81152] start/finish: 0:0, 3
   // [81152] start/finish: 1:2, 3
   //   n *.cpp *.h .. c:\home   
   // [78752] start/finish: 0:0, 4
   // [78752] start/finish: 1:2, 4
   // [78752] start/finish: 3:3, 4
   
   //  this is called once for each folder in command list
   for (unsigned i = start; i <= finish; i++) {
      read_long_files (target[i]);
   }

   //***********************************************
   process_exclusions ();

   //***********************************************
   //              Sort directory data
   //***********************************************
   if (filecount > 0) {
      sort_filelist ();
   }

   //  now do the file-listing...
   display_files ();
}

