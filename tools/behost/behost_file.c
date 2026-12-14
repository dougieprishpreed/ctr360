/* platform/xsdk/native_xsdk_file.c's write-through save, with stdio. */
static int CtrXsdkWriteThrough(const char *path, const void *header, unsigned headerBytes, const void *data, unsigned bytes)
{
	FILE *file = fopen(path, "wb");
	int result = 0;
	if (file == NULL)
		return -1;
	if ((headerBytes && fwrite(header, 1, headerBytes, file) != headerBytes) || (bytes && fwrite(data, 1, bytes, file) != bytes))
		result = -1;
	if (fclose(file) != 0)
		result = -1;
	return result;
}
