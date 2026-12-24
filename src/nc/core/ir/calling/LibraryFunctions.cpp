/* The file is part of Snowman decompiler. */
/* See doc/licenses.asciidoc for the licensing information. */

#include "LibraryFunctions.h"

#include <QHash>

namespace nc {
namespace core {
namespace ir {
namespace calling {

namespace {

struct Function {
    const char *name;
    const char *prototype;
};

QHash<QString, QString> createPrototypes() {
    static const Function functions[] = {
        // Memory and strings.
        {"memcpy", "pppz"}, {"memmove", "pppz"}, {"memset", "ppiz"}, {"memcmp", "ippz"}, {"memchr", "ppiz"},
        {"memrchr", "ppiz"}, {"bcopy", "vppz"}, {"bzero", "vpz"}, {"memmem", "ppzpz"}, {"mempcpy", "pppz"},
        {"strlen", "zp"}, {"strnlen", "zpz"}, {"strcpy", "ppp"}, {"strncpy", "pppz"}, {"stpcpy", "ppp"},
        {"stpncpy", "pppz"}, {"strcat", "ppp"}, {"strncat", "pppz"}, {"strlcpy", "zppz"}, {"strlcat", "zppz"},
        {"strcmp", "ipp"}, {"strncmp", "ippz"}, {"strcasecmp", "ipp"}, {"strncasecmp", "ippz"}, {"strcoll", "ipp"},
        {"strxfrm", "zppz"}, {"strchr", "ppi"}, {"strrchr", "ppi"}, {"strstr", "ppp"}, {"strcasestr", "ppp"},
        {"strpbrk", "ppp"}, {"strspn", "zpp"}, {"strcspn", "zpp"}, {"strtok", "ppp"}, {"strtok_r", "pppp"},
        {"strsep", "ppp"}, {"strdup", "pp"}, {"strndup", "ppz"}, {"strerror", "pi"}, {"strsignal", "pi"},
        {"wcslen", "zp"}, {"wcscpy", "ppp"}, {"wcsncpy", "pppz"}, {"wcscmp", "ipp"}, {"wcsncmp", "ippz"},
        {"wcschr", "ppi"}, {"wcsstr", "ppp"}, {"wmemcpy", "pppz"}, {"wmemmove", "pppz"}, {"wmemset", "ppiz"},
        {"wmemcmp", "ippz"}, {"wmemchr", "ppiz"}, {"mbstowcs", "zppz"}, {"wcstombs", "zppz"}, {"mbtowc", "ippz"},
        {"wctomb", "ipi"}, {"mbrtowc", "zppzp"}, {"wcrtomb", "zpip"}, {"mbrlen", "zpzp"}, {"mbsrtowcs", "zppzp"},
        {"wcsrtombs", "zppzp"}, {"mbsnrtowcs", "zppzzp"}, {"wcsnrtombs", "zppzzp"}, {"btowc", "ii"}, {"wctob", "ii"},
        {"__memcpy_chk", "pppzz"}, {"__memmove_chk", "pppzz"}, {"__memset_chk", "ppizz"}, {"__strcpy_chk", "pppz"},
        {"__strncpy_chk", "pppzz"}, {"__strncpy_chk2", "pppzzz"}, {"__strcat_chk", "pppz"},
        {"__strncat_chk", "pppzz"}, {"__strlen_chk", "zpz"}, {"__strlcpy_chk", "zppzz"}, {"__strlcat_chk", "zppzz"},
        {"__strchr_chk", "ppiz"}, {"__strrchr_chk", "ppiz"},
        // Allocation and process.
        {"malloc", "pz"}, {"calloc", "pzz"}, {"realloc", "ppz"}, {"reallocarray", "ppzz"}, {"free", "vp"},
        {"memalign", "pzz"}, {"aligned_alloc", "pzz"}, {"posix_memalign", "ipzz"}, {"valloc", "pz"},
        {"malloc_usable_size", "zp"}, {"abort", "v"}, {"exit", "vi"}, {"_exit", "vi"}, {"_Exit", "vi"},
        {"quick_exit", "vi"}, {"atexit", "ip"}, {"getenv", "pp"}, {"setenv", "ippi"}, {"unsetenv", "ip"},
        {"putenv", "ip"}, {"system", "ip"}, {"abs", "ii"}, {"labs", "ll"}, {"atoi", "ip"}, {"atol", "lp"},
        {"atoll", "qp"}, {"atof", "dp"}, {"strtol", "lppi"}, {"strtoul", "zppi"}, {"strtoll", "qppi"},
        {"strtoull", "qppi"}, {"strtod", "dpp"}, {"strtof", "fpp"}, {"qsort", "vpzzp"}, {"bsearch", "pppzzp"},
        {"rand", "i"}, {"srand", "vu"}, {"random", "l"}, {"srandom", "vu"}, {"rand_r", "ip"}, {"drand48", "d"},
        {"arc4random", "u"}, {"arc4random_uniform", "uu"}, {"arc4random_buf", "vpz"}, {"setjmp", "ip"},
        {"_setjmp", "ip"}, {"sigsetjmp", "ipi"}, {"longjmp", "vpi"}, {"_longjmp", "vpi"}, {"siglongjmp", "vpi"},
        {"fork", "i"}, {"vfork", "i"}, {"execv", "ipp"}, {"execve", "ippp"}, {"execvp", "ipp"}, {"waitpid", "iipi"},
        {"wait", "ip"}, {"kill", "iii"}, {"raise", "ii"}, {"getpid", "i"}, {"getppid", "i"}, {"gettid", "i"},
        {"getuid", "u"}, {"geteuid", "u"}, {"getgid", "u"}, {"getegid", "u"}, {"signal", "pip"},
        {"sigaction", "iipp"}, {"sigemptyset", "ip"}, {"sigfillset", "ip"}, {"sigaddset", "ipi"},
        {"sigprocmask", "iipp"}, {"sysconf", "li"}, {"getauxval", "zz"}, {"getpagesize", "i"}, {"prctl", "ii."},
        {"syscall", "ll."}, {"__errno", "p"}, {"__errno_location", "p"}, {"perror", "vp"}, {"dl_iterate_phdr", "ipp"},
        {"dlopen", "ppi"}, {"dlsym", "ppp"}, {"dlclose", "ip"}, {"dlerror", "p"}, {"dladdr", "ipp"},
        {"setlocale", "pip"}, {"localeconv", "p"}, {"newlocale", "pipp"}, {"uselocale", "pp"}, {"freelocale", "vp"},
        {"getopt", "iipp"},
        // Files.
        {"fopen", "ppp"}, {"fopen64", "ppp"}, {"freopen", "pppp"}, {"fdopen", "pip"}, {"fclose", "ip"},
        {"fflush", "ip"}, {"fread", "zpzzp"}, {"fwrite", "zpzzp"}, {"fgetc", "ip"}, {"getc", "ip"}, {"getchar", "i"},
        {"fputc", "iip"}, {"putc", "iip"}, {"putchar", "ii"}, {"ungetc", "iip"}, {"fgets", "ppip"}, {"fputs", "ipp"},
        {"puts", "ip"}, {"fseek", "ipli"}, {"ftell", "lp"}, {"fseeko", "ipli"}, {"ftello", "lp"}, {"rewind", "vp"},
        {"feof", "ip"}, {"ferror", "ip"}, {"clearerr", "vp"}, {"fileno", "ip"}, {"setvbuf", "ippiz"},
        {"setbuf", "vpp"}, {"tmpfile", "p"}, {"remove", "ip"}, {"rename", "ipp"}, {"getline", "lppp"},
        {"getdelim", "lppip"}, {"printf", "ip."}, {"fprintf", "ipp."}, {"dprintf", "iip."}, {"sprintf", "ipp."},
        {"snprintf", "ipzp."}, {"asprintf", "ipp."}, {"vprintf", "ipp"}, {"vfprintf", "ippp"}, {"vsprintf", "ippp"},
        {"vsnprintf", "ipzpp"}, {"vasprintf", "ippp"}, {"scanf", "ip."}, {"fscanf", "ipp."}, {"sscanf", "ipp."},
        {"vsscanf", "ippp"}, {"vfscanf", "ippp"}, {"__printf_chk", "iip."}, {"__fprintf_chk", "ipip."},
        {"__sprintf_chk", "ipizp."}, {"__snprintf_chk", "ipzizp."}, {"__asprintf_chk", "ipip."},
        {"__vsprintf_chk", "ipizpp"}, {"__vsnprintf_chk", "ipzizpp"}, {"__vfprintf_chk", "ipipp"},
        {"__vprintf_chk", "iipp"}, {"__vasprintf_chk", "ipipp"}, {"__isoc99_sscanf", "ipp."},
        {"__isoc99_fscanf", "ipp."}, {"__isoc99_scanf", "ip."}, {"__isoc23_sscanf", "ipp."},
        {"__isoc23_fscanf", "ipp."}, {"__isoc23_scanf", "ip."}, {"open", "ipi."}, {"open64", "ipi."},
        {"openat", "iipi."}, {"creat", "ipu"}, {"close", "ii"}, {"read", "lipz"}, {"write", "lipz"},
        {"pread", "lipzl"}, {"pwrite", "lipzl"}, {"pread64", "lipzq"}, {"pwrite64", "lipzq"}, {"readv", "lipi"},
        {"writev", "lipi"}, {"lseek", "lili"}, {"lseek64", "qiqi"}, {"dup", "ii"}, {"dup2", "iii"}, {"pipe", "ip"},
        {"pipe2", "ipi"}, {"fcntl", "iii."}, {"ioctl", "iii."}, {"fsync", "ii"}, {"fdatasync", "ii"},
        {"ftruncate", "iil"}, {"ftruncate64", "iiq"}, {"truncate", "ipl"}, {"access", "ipi"}, {"faccessat", "iipii"},
        {"stat", "ipp"}, {"lstat", "ipp"}, {"fstat", "iip"}, {"fstatat", "iippi"}, {"stat64", "ipp"},
        {"fstat64", "iip"}, {"lstat64", "ipp"}, {"statvfs", "ipp"}, {"chmod", "ipu"}, {"fchmod", "iiu"},
        {"chown", "ipuu"}, {"mkdir", "ipu"}, {"rmdir", "ip"}, {"unlink", "ip"}, {"unlinkat", "iipi"}, {"link", "ipp"},
        {"symlink", "ipp"}, {"readlink", "lppz"}, {"realpath", "ppp"}, {"getcwd", "ppz"}, {"chdir", "ip"},
        {"umask", "uu"}, {"opendir", "pp"}, {"fdopendir", "pi"}, {"readdir", "pp"}, {"readdir_r", "ippp"},
        {"closedir", "ip"}, {"rewinddir", "vp"}, {"mmap", "ppziiil"}, {"mmap64", "ppziiiq"}, {"munmap", "ipz"},
        {"mprotect", "ipzi"}, {"madvise", "ipzi"}, {"msync", "ipzi"}, {"flock", "iii"}, {"poll", "ipzi"},
        {"select", "iipppp"}, {"isatty", "ii"}, {"mkstemp", "ip"}, {"mktemp", "pp"}, {"sendfile", "liipz"},
        {"utimensat", "iippi"}, {"__open_2", "ipi"}, {"__openat_2", "iipi"}, {"__read_chk", "lipzz"},
        {"__write_chk", "lipzz"}, {"__pread_chk", "lipzlz"}, {"__pwrite_chk", "lipzlz"}, {"__umask_chk", "uu"},
        {"__FD_SET_chk", "vipz"}, {"__FD_CLR_chk", "vipz"}, {"__FD_ISSET_chk", "iipz"},
        // Characters.
        {"isalpha", "ii"}, {"isdigit", "ii"}, {"isalnum", "ii"}, {"isspace", "ii"}, {"isupper", "ii"},
        {"islower", "ii"}, {"isxdigit", "ii"}, {"ispunct", "ii"}, {"isprint", "ii"}, {"iscntrl", "ii"},
        {"isgraph", "ii"}, {"isblank", "ii"}, {"toupper", "ii"}, {"tolower", "ii"}, {"towupper", "uu"},
        {"towlower", "uu"}, {"iswalpha", "iu"}, {"iswdigit", "iu"}, {"iswspace", "iu"}, {"iswalnum", "iu"},
        {"iswupper", "iu"}, {"iswlower", "iu"}, {"iswprint", "iu"}, {"isdigit_l", "iip"}, {"isxdigit_l", "iip"},
        {"isupper_l", "iip"}, {"islower_l", "iip"}, {"toupper_l", "iip"}, {"tolower_l", "iip"}, {"strcoll_l", "ippp"},
        {"strxfrm_l", "zppzp"}, {"strtod_l", "dppp"}, {"strtoll_l", "qppip"}, {"strtoull_l", "qppip"},
        {"strftime_l", "zpzppp"},
        // Time.
        {"time", "lp"}, {"clock", "l"}, {"clock_gettime", "iip"}, {"clock_getres", "iip"}, {"clock_settime", "iip"},
        {"gettimeofday", "ipp"}, {"nanosleep", "ipp"}, {"clock_nanosleep", "iiipp"}, {"usleep", "iu"},
        {"sleep", "uu"}, {"gmtime", "pp"}, {"gmtime_r", "ppp"}, {"localtime", "pp"}, {"localtime_r", "ppp"},
        {"mktime", "lp"}, {"timegm", "lp"}, {"strftime", "zpzpp"}, {"strptime", "pppp"}, {"asctime", "pp"},
        {"ctime", "pp"}, {"difftime", "dll"},
        // Mathematics.
        {"sin", "dd"}, {"cos", "dd"}, {"tan", "dd"}, {"asin", "dd"}, {"acos", "dd"}, {"atan", "dd"}, {"atan2", "ddd"},
        {"sinh", "dd"}, {"cosh", "dd"}, {"tanh", "dd"}, {"asinh", "dd"}, {"acosh", "dd"}, {"atanh", "dd"},
        {"exp", "dd"}, {"exp2", "dd"}, {"expm1", "dd"}, {"log", "dd"}, {"log2", "dd"}, {"log10", "dd"},
        {"log1p", "dd"}, {"pow", "ddd"}, {"sqrt", "dd"}, {"cbrt", "dd"}, {"hypot", "ddd"}, {"fabs", "dd"},
        {"fmod", "ddd"}, {"remainder", "ddd"}, {"floor", "dd"}, {"ceil", "dd"}, {"trunc", "dd"}, {"round", "dd"},
        {"rint", "dd"}, {"nearbyint", "dd"}, {"lround", "ld"}, {"lrint", "ld"}, {"llround", "qd"}, {"llrint", "qd"},
        {"ldexp", "ddi"}, {"scalbn", "ddi"}, {"scalbln", "ddl"}, {"frexp", "ddp"}, {"modf", "ddp"}, {"fmin", "ddd"},
        {"fmax", "ddd"}, {"fdim", "ddd"}, {"fma", "dddd"}, {"copysign", "ddd"}, {"erf", "dd"}, {"erfc", "dd"},
        {"tgamma", "dd"}, {"lgamma", "dd"}, {"logb", "dd"}, {"ilogb", "id"}, {"sincos", "vdpp"}, {"nextafter", "ddd"},
        {"sinf", "ff"}, {"cosf", "ff"}, {"tanf", "ff"}, {"asinf", "ff"}, {"acosf", "ff"}, {"atanf", "ff"},
        {"atan2f", "fff"}, {"sinhf", "ff"}, {"coshf", "ff"}, {"tanhf", "ff"}, {"asinhf", "ff"}, {"acoshf", "ff"},
        {"atanhf", "ff"}, {"expf", "ff"}, {"exp2f", "ff"}, {"expm1f", "ff"}, {"logf", "ff"}, {"log2f", "ff"},
        {"log10f", "ff"}, {"log1pf", "ff"}, {"powf", "fff"}, {"sqrtf", "ff"}, {"cbrtf", "ff"}, {"hypotf", "fff"},
        {"fabsf", "ff"}, {"fmodf", "fff"}, {"remainderf", "fff"}, {"floorf", "ff"}, {"ceilf", "ff"}, {"truncf", "ff"},
        {"roundf", "ff"}, {"rintf", "ff"}, {"nearbyintf", "ff"}, {"lroundf", "lf"}, {"lrintf", "lf"},
        {"llroundf", "qf"}, {"ldexpf", "ffi"}, {"scalbnf", "ffi"}, {"frexpf", "ffp"}, {"modff", "ffp"},
        {"fminf", "fff"}, {"fmaxf", "fff"}, {"fdimf", "fff"}, {"fmaf", "ffff"}, {"copysignf", "fff"}, {"erff", "ff"},
        {"erfcf", "ff"}, {"sincosf", "vfpp"},
        // Threads.
        {"pthread_create", "ipppp"}, {"pthread_join", "izp"}, {"pthread_detach", "iz"}, {"pthread_self", "z"},
        {"pthread_equal", "izz"}, {"pthread_exit", "vp"}, {"pthread_kill", "izi"}, {"pthread_once", "ipp"},
        {"pthread_key_create", "ipp"}, {"pthread_key_delete", "ii"}, {"pthread_getspecific", "pi"},
        {"pthread_setspecific", "iip"}, {"pthread_mutex_init", "ipp"}, {"pthread_mutex_destroy", "ip"},
        {"pthread_mutex_lock", "ip"}, {"pthread_mutex_trylock", "ip"}, {"pthread_mutex_unlock", "ip"},
        {"pthread_mutex_timedlock", "ipp"}, {"pthread_mutexattr_init", "ip"}, {"pthread_mutexattr_destroy", "ip"},
        {"pthread_mutexattr_settype", "ipi"}, {"pthread_cond_init", "ipp"}, {"pthread_cond_destroy", "ip"},
        {"pthread_cond_wait", "ipp"}, {"pthread_cond_timedwait", "ippp"}, {"pthread_cond_signal", "ip"},
        {"pthread_cond_broadcast", "ip"}, {"pthread_condattr_init", "ip"}, {"pthread_condattr_destroy", "ip"},
        {"pthread_condattr_setclock", "ipi"}, {"pthread_rwlock_init", "ipp"}, {"pthread_rwlock_destroy", "ip"},
        {"pthread_rwlock_rdlock", "ip"}, {"pthread_rwlock_wrlock", "ip"}, {"pthread_rwlock_tryrdlock", "ip"},
        {"pthread_rwlock_trywrlock", "ip"}, {"pthread_rwlock_unlock", "ip"}, {"pthread_attr_init", "ip"},
        {"pthread_attr_destroy", "ip"}, {"pthread_attr_setdetachstate", "ipi"}, {"pthread_attr_setstacksize", "ipz"},
        {"pthread_attr_getstack", "ippp"}, {"pthread_getattr_np", "izp"}, {"pthread_setname_np", "izp"},
        {"pthread_sigmask", "iipp"}, {"pthread_atfork", "ippp"}, {"sem_init", "ipiu"}, {"sem_destroy", "ip"},
        {"sem_wait", "ip"}, {"sem_trywait", "ip"}, {"sem_timedwait", "ipp"}, {"sem_post", "ip"},
        {"sem_getvalue", "ipp"}, {"sched_yield", "i"}, {"sched_setaffinity", "iizp"}, {"sched_getaffinity", "iizp"},
        // Network.
        {"socket", "iiii"}, {"socketpair", "iiiip"}, {"bind", "iipu"}, {"listen", "iii"}, {"accept", "iipp"},
        {"accept4", "iippi"}, {"connect", "iipu"}, {"shutdown", "iii"}, {"send", "lipzi"}, {"recv", "lipzi"},
        {"sendto", "lipzipu"}, {"recvfrom", "lipzipp"}, {"sendmsg", "lipi"}, {"recvmsg", "lipi"},
        {"setsockopt", "iiiipu"}, {"getsockopt", "iiiipp"}, {"getsockname", "iipp"}, {"getpeername", "iipp"},
        {"gethostname", "ipz"}, {"gethostbyname", "pp"}, {"gethostbyaddr", "ppui"}, {"getaddrinfo", "ipppp"},
        {"freeaddrinfo", "vp"}, {"gai_strerror", "pi"}, {"getnameinfo", "ipupzpzi"}, {"inet_pton", "iipp"},
        {"inet_ntop", "pippu"}, {"inet_addr", "up"}, {"inet_aton", "ipp"}, {"if_nametoindex", "up"},
        {"if_indextoname", "pup"}, {"epoll_create", "ii"}, {"epoll_create1", "ii"}, {"epoll_ctl", "iiiip"},
        {"epoll_wait", "iipii"}, {"eventfd", "iui"},
        // Logging and Android.
        {"openlog", "vpii"}, {"syslog", "vip."}, {"__syslog_chk", "viip."}, {"closelog", "v"},
        {"__android_log_write", "iipp"}, {"__android_log_print", "iipp."}, {"__android_log_vprint", "iippp"},
        {"__android_log_assert", "vppp."}, {"__android_log_buf_write", "iiipp"},
        {"__android_log_is_loggable", "iipi"}, {"android_set_abort_message", "vp"}, {"__system_property_get", "ipp"},
        {"__system_property_find", "pp"}, {"__system_property_read", "ippp"}, {"__assert", "vpip"},
        {"__assert2", "vpipp"}, {"__assert_fail", "vppup"}, {"AndroidBitmap_getInfo", "ippp"},
        {"AndroidBitmap_lockPixels", "ippp"}, {"AndroidBitmap_unlockPixels", "ipp"},
        {"AAssetManager_fromJava", "ppp"}, {"AAssetManager_open", "pppi"}, {"AAssetManager_openDir", "ppp"},
        {"AAssetDir_close", "vp"}, {"AAssetDir_getNextFileName", "pp"}, {"AAsset_close", "vp"},
        {"AAsset_read", "ippz"}, {"AAsset_seek", "lpli"}, {"AAsset_getBuffer", "pp"}, {"AAsset_getLength", "lp"},
        {"AAsset_getRemainingLength", "lp"}, {"ANativeWindow_fromSurface", "ppp"}, {"ANativeWindow_release", "vp"},
        {"ANativeWindow_acquire", "vp"}, {"ANativeWindow_getWidth", "ip"}, {"ANativeWindow_getHeight", "ip"},
        {"ANativeWindow_setBuffersGeometry", "ipiii"}, {"ANativeWindow_lock", "ippp"},
        {"ANativeWindow_unlockAndPost", "ip"}, {"ALooper_prepare", "pi"}, {"ALooper_forThread", "p"},
        // zlib.
        {"inflateInit_", "ippi"}, {"inflateInit2_", "ipipi"}, {"inflate", "ipi"}, {"inflateEnd", "ip"},
        {"inflateReset", "ip"}, {"inflateSync", "ip"}, {"deflateInit_", "ipipi"}, {"deflateInit2_", "ipiiiiipi"},
        {"deflate", "ipi"}, {"deflateEnd", "ip"}, {"deflateReset", "ip"}, {"deflateParams", "ipii"},
        {"deflateBound", "zpz"}, {"compress", "ipppz"}, {"compress2", "ipppzi"}, {"compressBound", "zz"},
        {"uncompress", "ipppz"}, {"crc32", "zzpu"}, {"adler32", "zzpu"}, {"gzopen", "ppp"}, {"gzread", "ippu"},
        {"gzwrite", "ippu"}, {"gzclose", "ip"}, {"gzgets", "pppi"}, {"zlibVersion", "p"}, {"zError", "pi"},
        // Support for C++ and the compiler.
        {"__stack_chk_fail", "v"}, {"__cxa_atexit", "ippp"}, {"__cxa_finalize", "vp"},
        {"__cxa_thread_atexit_impl", "ippp"}, {"__cxa_allocate_exception", "pz"}, {"__cxa_free_exception", "vp"},
        {"__cxa_throw", "vppp"}, {"__cxa_rethrow", "v"}, {"__cxa_begin_catch", "pp"}, {"__cxa_end_catch", "v"},
        {"__cxa_get_exception_ptr", "pp"}, {"__cxa_bad_cast", "v"}, {"__cxa_bad_typeid", "v"},
        {"__cxa_throw_bad_array_new_length", "v"}, {"__cxa_pure_virtual", "v"}, {"__cxa_deleted_virtual", "v"},
        {"__cxa_guard_acquire", "ip"}, {"__cxa_guard_release", "vp"}, {"__cxa_guard_abort", "vp"},
        {"__cxa_demangle", "ppppp"}, {"__cxa_get_globals", "p"}, {"__cxa_get_globals_fast", "p"},
        {"__cxa_uncaught_exceptions", "i"}, {"__cxa_current_exception_type", "p"}, {"__dynamic_cast", "ppppl"},
        {"__register_atfork", "ipppp"}, {"__emutls_get_address", "pp"}, {"__tls_get_addr", "pp"},
        {"_Unwind_Resume", "vp"}, {"_Unwind_RaiseException", "ip"}, {"_Unwind_DeleteException", "vp"},
        {"_Unwind_GetIP", "zp"}, {"_Unwind_Backtrace", "ipp"}, {"_ZSt9terminatev", "v"}, {"_ZSt10unexpectedv", "v"},
        {"_Znwm", "pz"}, {"_Znam", "pz"}, {"_Znwj", "pz"}, {"_Znaj", "pz"}, {"_ZnwmRKSt9nothrow_t", "pzp"},
        {"_ZnamRKSt9nothrow_t", "pzp"}, {"_ZnwjRKSt9nothrow_t", "pzp"}, {"_ZnajRKSt9nothrow_t", "pzp"},
        {"_ZnwmSt11align_val_t", "pzz"}, {"_ZnamSt11align_val_t", "pzz"}, {"_ZdlPv", "vp"}, {"_ZdaPv", "vp"},
        {"_ZdlPvm", "vpz"}, {"_ZdaPvm", "vpz"}, {"_ZdlPvj", "vpz"}, {"_ZdaPvj", "vpz"},
        {"_ZdlPvSt11align_val_t", "vpz"}, {"_ZdlPvmSt11align_val_t", "vpzz"}
    };
    QHash<QString, QString> result;
    for (const auto &function : functions) {
        result.insert(QLatin1String(function.name), QLatin1String(function.prototype));
    }
    return result;
}

} // anonymous namespace

QString LibraryFunctions::getPrototype(const QString &name) {
    static const auto prototypes = createPrototypes();
    return prototypes.value(name);
}

}}}} // namespace nc::core::ir::calling

/* vim:set et sts=4 sw=4: */
