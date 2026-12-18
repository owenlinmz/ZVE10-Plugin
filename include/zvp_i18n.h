#ifndef ZVP_I18N_H
#define ZVP_I18N_H

#if (defined(ZVP_LANG_EN) + defined(ZVP_LANG_VI) + defined(ZVP_LANG_JA) + defined(ZVP_LANG_TH)) > 1
#error "Select a single UI language"
#elif defined(ZVP_LANG_VI)
#define ZVP_TR(zh, en, vi, ja, th) (vi)
#elif defined(ZVP_LANG_JA)
#define ZVP_TR(zh, en, vi, ja, th) (ja)
#elif defined(ZVP_LANG_TH)
#define ZVP_TR(zh, en, vi, ja, th) (th)
#elif defined(ZVP_LANG_EN)
#define ZVP_TR(zh, en, vi, ja, th) (en)
#else
#define ZVP_TR(zh, en, vi, ja, th) (zh)
#endif

#endif /* ZVP_I18N_H */
