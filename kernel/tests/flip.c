// flip FILE COUNT SEED LIMIT...: puts random bytes at COUNT random places, each below one of the LIMITs
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

int main(int n, char **v)
{
	int fd = n > 4 ? open(v[1], O_WRONLY) : -1;
	if (fd < 0)
		return 1;
	srandom(atoi(v[3]));
	for (int k = atoi(v[2]); k > 0; k--) {
		char c = random();
		long at = random() % atol(v[4 + random() % (n - 4)]);
		if (pwrite(fd, &c, 1, at) != 1)
			return 1;
	}
	return 0;
}
