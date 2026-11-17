/*
 * The one piece of the channel both ends have to agree on: how a line becomes
 * argv. It is a header on purpose — each end compiles it and neither links the
 * other's library, because the compositor's half needs wayland-server and a
 * client's half must not.
 */
#ifndef UMBRELLA_LIB_CONTROL_FRAMING_H
#define UMBRELLA_LIB_CONTROL_FRAMING_H

#define CONTROL_MAX_ARGV 32

/*
 * Splits in place: argv points into `line` and the spaces become terminators.
 * Returns the argument count, which is 0 for an empty line.
 */
static inline int control_split(char *line, char **argv, int max) {
	int argc = 0;
	char *p = line;

	while (*p != '\0' && argc < max) {
		while (*p == ' ' || *p == '\t') {
			*p++ = '\0';
		}
		if (*p == '\0') {
			break;
		}
		argv[argc++] = p;
		while (*p != '\0' && *p != ' ' && *p != '\t') {
			p++;
		}
	}
	return argc;
}

#endif
