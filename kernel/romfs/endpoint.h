/* The ROMFS FILE endpoint (kernel/romfs/endpoint.c), loader CODE group. */
#ifndef KONAOS_ROMFS_ENDPOINT_H
#define KONAOS_ROMFS_ENDPOINT_H

/**
 * Publish channel-call endpoint row IPC_EP_ROMFS with no open file.  Boot,
 * from the loader group, after ipc_core_init and before the first bind.
 */
void romfs_endpoint_install(void);

#endif
