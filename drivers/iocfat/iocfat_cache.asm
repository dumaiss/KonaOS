; -----------------------------------------------------------------------------
; The IOC-FAT cache occupies dedicated physical backing. Reset prepares the
; linked pages and the loader registers the bulk extent. The driver reaches
; it by offset through the nucleus's bulk_read, bulk_write and bulk_copy_out
; callbacks. Layout (iocfat.c, IOCFAT_CACHE_*): 32 slots of 512 bytes followed
; by 8 file-path records of 128 bytes.
; -----------------------------------------------------------------------------

	.module iocfat_cache

	.area _DRIVER_CACHE

iocfat_cache_extent:
	.ds	32 * 512 + 8 * 128
