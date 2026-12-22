/*-
 * Copyright (c) 2026 Kyle Evans <kevans@FreeBSD.org>
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <atf-c.h>
#include <sys/param.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <pkg.h>
#include <private/pkg.h>
#include <private/fetch.h>

/*
 * These tests exercise the client side of the pkg protocol spoken over
 * ssh:// and tcp://, through tcp:// to a server forked on a random localhost
 * port: either pkg_sshserve() itself, serving the files of the current
 * directory, or one answering a single request with a fixed reply.
 *
 * The connection is kept from one file to the next, so a transfer which does
 * not complete must not leave anything behind for the next request to take
 * for its reply.
 */

static const char content[] = "the content of a package, or nearly\n";

struct tcp_server {
	pid_t	pid;
	int	port;
};

static int
tcp_listen(int *port)
{
	struct sockaddr_in addr;
	socklen_t addrlen;
	int listen_fd;

	listen_fd = socket(AF_INET, SOCK_STREAM, 0);
	ATF_REQUIRE_MSG(listen_fd != -1, "socket: %s", strerror(errno));

	memset(&addr, 0, sizeof(addr));
	addr.sin_family = AF_INET;
	addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	addr.sin_port = 0;

	ATF_REQUIRE_MSG(bind(listen_fd, (struct sockaddr *)&addr,
	    sizeof(addr)) == 0, "bind: %s", strerror(errno));
	ATF_REQUIRE_MSG(listen(listen_fd, 4) == 0,
	    "listen: %s", strerror(errno));

	addrlen = sizeof(addr);
	ATF_REQUIRE_MSG(getsockname(listen_fd, (struct sockaddr *)&addr,
	    &addrlen) == 0, "getsockname: %s", strerror(errno));
	*port = ntohs(addr.sin_port);

	return (listen_fd);
}

/*
 * Serve each connection with pkg_sshserve() in a child of its own, until
 * killed.
 */
static void
sshserve(int listen_fd)
{
	int cfd, rootfd;

	rootfd = open(".", O_DIRECTORY);
	if (rootfd == -1)
		_exit(1);
	for (;;) {
		cfd = accept(listen_fd, NULL, NULL);
		if (cfd == -1)
			_exit(1);
		if (fork() == 0) {
			dup2(cfd, STDIN_FILENO);
			dup2(cfd, STDOUT_FILENO);
			close(cfd);
			setvbuf(stdout, NULL, _IONBF, 0);
			_exit(pkg_sshserve(rootfd));
		}
		close(cfd);
	}
}

/* The reply of a server which never answers */
static const char noreply[] = "";

/*
 * Greet a single connection, then answer its first request with reply, by
 * closing the connection when reply is NULL, or never when it is noreply.
 */
static void
brokenserve(int listen_fd, const char *reply)
{
	char req[1024];
	int cfd;

	cfd = accept(listen_fd, NULL, NULL);
	if (cfd == -1)
		_exit(1);
	dprintf(cfd, "ok: pkg test\n");
	if (read(cfd, req, sizeof(req)) <= 0)
		_exit(1);
	if (reply == noreply)
		for (;;)
			pause();
	if (reply != NULL)
		dprintf(cfd, "%s", reply);
	close(cfd);
	_exit(0);
}

/*
 * Fork the server, pkg_sshserve() or a broken one answering with reply, and
 * set up pkg for the client.
 */
static struct tcp_server
server_start(bool broken, const char *reply)
{
	struct tcp_server srv;
	int listen_fd;

	signal(SIGPIPE, SIG_IGN);
	/*
	 * A client waiting for what never comes fails rather than hangs,
	 * sooner when a test sets its own timeout
	 */
	ATF_REQUIRE_EQ(0, setenv("FETCH_TIMEOUT", "5", 0));
	ATF_REQUIRE_EQ(EPKG_OK, pkg_ini(NULL, NULL, 0));
	listen_fd = tcp_listen(&srv.port);

	srv.pid = fork();
	ATF_REQUIRE_MSG(srv.pid != -1, "fork: %s", strerror(errno));

	if (srv.pid == 0) {
		signal(SIGPIPE, SIG_IGN);
		signal(SIGCHLD, SIG_IGN);
		if (broken)
			brokenserve(listen_fd, reply);
		sshserve(listen_fd);
		_exit(1);
	}
	close(listen_fd);

	return (srv);
}

static void
server_stop(struct tcp_server *srv)
{
	pkg_shutdown();
	kill(srv->pid, SIGTERM);
	waitpid(srv->pid, NULL, 0);
}

static void
make_file(const char *path, const char *data, size_t len)
{
	int fd;

	fd = open(path, O_CREAT | O_TRUNC | O_WRONLY, 0644);
	ATF_REQUIRE_MSG(fd != -1, "open %s: %s", path, strerror(errno));
	ATF_REQUIRE(write(fd, data, len) == (ssize_t)len);
	close(fd);
}

static void
tcp_repo(struct pkg_repo *repo, struct tcp_server *srv)
{
	memset(repo, 0, sizeof(*repo));
	ATF_REQUIRE(asprintf(&repo->url, "tcp://127.0.0.1:%d", srv->port) > 0);
}

/*
 * Open a fetch of target through a server answering with reply, which must
 * fail and leave no connection behind.
 */
static void
broken_fetch(const char *reply)
{
	struct tcp_server srv;
	struct pkg_repo repo;
	struct fetch_item fi = {0};
	char url[MAXPATHLEN];
	int fd;

	srv = server_start(true, reply);
	tcp_repo(&repo, &srv);
	snprintf(url, sizeof(url), "%s/target", repo.url);
	fi.url = url;
	fd = open("dest", O_CREAT | O_TRUNC | O_WRONLY, 0644);
	ATF_REQUIRE(fd != -1);

	ATF_REQUIRE_EQ(EPKG_FATAL, pkg_fetch_file_to_fd(&repo, fd, &fi,
	    false));
	ATF_REQUIRE_MSG(repo.fh == NULL, "the connection was kept");

	close(fd);
	free(repo.url);
	server_stop(&srv);
}

ATF_TC_WITHOUT_HEAD(tcp_bad_reply);
ATF_TC_WITHOUT_HEAD(tcp_fetch);
ATF_TC_WITHOUT_HEAD(tcp_lost);
ATF_TC_WITHOUT_HEAD(tcp_resume);
ATF_TC(tcp_timeout);
ATF_TC_WITHOUT_HEAD(tcp_too_big);

/* A reply which is neither "ok:" nor "ko:" fails the fetch */
ATF_TC_BODY(tcp_bad_reply, tc)
{
	broken_fetch("the end of a previous file\n");
}

/* A file is fetched whole */
ATF_TC_BODY(tcp_fetch, tc)
{
	struct tcp_server srv;
	struct pkg_repo repo;

	make_file("target", content, strlen(content));
	srv = server_start(false, NULL);
	tcp_repo(&repo, &srv);

	ATF_REQUIRE_EQ(EPKG_OK, pkg_fetch_file(&repo, "target", "dest", 0, -1,
	    strlen(content)));
	ATF_REQUIRE(atf_utils_compare_file("dest", content));

	fh_close(&repo);
	free(repo.url);
	server_stop(&srv);
}

/* A connection closed instead of a reply fails the fetch */
ATF_TC_BODY(tcp_lost, tc)
{
	broken_fetch(NULL);
}

/*
 * A transfer resumes past what was already fetched, which the server sends
 * all the same, and the next one on the connection completes.
 */
ATF_TC_BODY(tcp_resume, tc)
{
	struct tcp_server srv;
	struct pkg_repo repo;

	make_file("target", content, strlen(content));
	make_file("dest", content, 10);
	srv = server_start(false, NULL);
	tcp_repo(&repo, &srv);

	ATF_REQUIRE_EQ(EPKG_OK, pkg_fetch_file(&repo, "target", "dest", 0, 10,
	    strlen(content)));
	ATF_REQUIRE(atf_utils_compare_file("dest", content));
	ATF_REQUIRE_EQ(EPKG_OK, pkg_fetch_file(&repo, "target", "dest2", 0,
	    -1, strlen(content)));
	ATF_REQUIRE(atf_utils_compare_file("dest2", content));

	fh_close(&repo);
	free(repo.url);
	server_stop(&srv);
}

/*
 * A server which stops answering fails the fetch once the timeout expires,
 * though the connection is a blocking one.
 */
ATF_TC_HEAD(tcp_timeout, tc)
{
	/* Fail rather than hang with the timeout ignored */
	atf_tc_set_md_var(tc, "timeout", "30");
}

ATF_TC_BODY(tcp_timeout, tc)
{
	ATF_REQUIRE_EQ(0, setenv("FETCH_TIMEOUT", "1", 1));
	broken_fetch(noreply);
}

/*
 * A file bigger than expected is not fetched, and the next one is fetched
 * whole.
 */
ATF_TC_BODY(tcp_too_big, tc)
{
	struct tcp_server srv;
	struct pkg_repo repo;

	make_file("target", content, strlen(content));
	/* Retries would read what the failure left, and could hide it */
	ATF_REQUIRE_EQ(0, setenv("FETCH_RETRY", "0", 1));
	srv = server_start(false, NULL);
	tcp_repo(&repo, &srv);

	ATF_REQUIRE_EQ(EPKG_FATAL, pkg_fetch_file(&repo, "target", "dest", 0,
	    -1, strlen(content) - 1));
	ATF_REQUIRE_EQ(EPKG_OK, pkg_fetch_file(&repo, "target", "dest2", 0,
	    -1, strlen(content)));
	ATF_REQUIRE(atf_utils_compare_file("dest2", content));

	fh_close(&repo);
	free(repo.url);
	server_stop(&srv);
}

ATF_TP_ADD_TCS(tp)
{
	ATF_TP_ADD_TC(tp, tcp_bad_reply);
	ATF_TP_ADD_TC(tp, tcp_fetch);
	ATF_TP_ADD_TC(tp, tcp_lost);
	ATF_TP_ADD_TC(tp, tcp_resume);
	ATF_TP_ADD_TC(tp, tcp_timeout);
	ATF_TP_ADD_TC(tp, tcp_too_big);

	return (atf_no_error());
}
