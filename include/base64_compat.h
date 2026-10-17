#ifndef BASE64_COMPAT_H
#define BASE64_COMPAT_H

#ifdef __cplusplus
#include <WString.h>

#ifndef CORE_BASE64_H_
#define CORE_BASE64_H_
class base64 {
public:
    static String encode(const uint8_t * data, size_t length, bool doNewLines);
    static inline String encode(const String& text, bool doNewLines) {
        return encode((const uint8_t *) text.c_str(), text.length(), doNewLines);
    }
    static inline String encode(const uint8_t * data, size_t length) {
        return encode(data, length, false);
    }
    static inline String encode(const String& text) {
        return encode(text, false);
    }
};
#endif
#endif

#endif // BASE64_COMPAT_H
