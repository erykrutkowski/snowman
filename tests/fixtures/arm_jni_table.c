/* A numeric JNIEnv displacement deliberately coincides with a string address. */
typedef void *Ref;
typedef int (*Length)(Ref *, Ref);
__attribute__((section(".bait"),used)) const char bait[] = "offset-trap";

int Java_sample_Table_length(Ref *env, Ref owner, Ref array) {
    return ((Length *)*env)[171](env, array) + 1;
}

#ifdef __aarch64__
const char *actual_string(void) { return bait; }
#endif
