/*
 * fscrypto.h - compatibility alias for <linux/fscrypt_common.h>
 *
 * This header used to carry its own copy of the fscrypt definitions.
 * Those live in <linux/fscrypt_common.h> (with the supp/notsupp split in
 * <linux/fscrypt_supp.h> / <linux/fscrypt_notsupp.h>); keeping a second
 * copy here makes it impossible to include both headers in the same
 * translation unit.  Nothing includes this file any more, so just
 * forward to the real one.
 */

#ifndef _LINUX_FSCRYPTO_H
#define _LINUX_FSCRYPTO_H

#include <linux/fscrypt_common.h>

#endif	/* _LINUX_FSCRYPTO_H */
