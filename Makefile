# ============================================================================ #
#                                   webserv                                    #
# ============================================================================ #

NAME        := webserv

CXX         := c++
CXXFLAGS    := -Wall -Wextra -Werror -std=c++98
CPPFLAGS    := -I srcs -MMD -MP

SRC_DIR     := srcs
OBJ_DIR     := obj

# ---------------------------------------------------------------------------- #
#  Sources: each module has its own list so that teammates rarely edit the     #
#  same line. Paths are relative to $(SRC_DIR).                                #
# ---------------------------------------------------------------------------- #

MAIN_SRCS       := main.cpp

CONFIG_SRCS     := config/ConfigParser.cpp \
                   config/LocationConfig.cpp \
                   config/ServerConfig.cpp

CORE_SRCS       := core/Client.cpp \
                   core/ListenSocket.cpp \
                   core/Poller.cpp \
                   core/ServerManager.cpp \
                   core/Signals.cpp

HTTP_SRCS       := http/ConnectionInfo.cpp \
                   http/ErrorPages.cpp \
                   http/HttpRequest.cpp \
                   http/HttpResponse.cpp \
                   http/MimeTypes.cpp \
                   http/Multipart.cpp \
                   http/RequestDispatcher.cpp \
                   http/RequestParser.cpp \
                   http/Router.cpp \
                   http/StatusCodes.cpp

HANDLER_SRCS    := handlers/StaticFileHandler.cpp \
                   handlers/DeleteHandler.cpp \
                   handlers/UploadHandler.cpp

CGI_SRCS        := cgi/CgiEnvironment.cpp \
                   cgi/CgiProcess.cpp \
                   cgi/CgiResponseParser.cpp

UTILS_SRCS      := utils/FileUtils.cpp \
                   utils/Logger.cpp \
                   utils/StringUtils.cpp

SRCS    := $(addprefix $(SRC_DIR)/, $(MAIN_SRCS) $(CONFIG_SRCS) $(CORE_SRCS) \
            $(HTTP_SRCS) $(HANDLER_SRCS) $(CGI_SRCS) $(UTILS_SRCS))
OBJS    := $(SRCS:$(SRC_DIR)/%.cpp=$(OBJ_DIR)/%.o)
DEPS    := $(OBJS:.o=.d)

# ---------------------------------------------------------------------------- #
#  Rules                                                                       #
# ---------------------------------------------------------------------------- #

all: $(NAME)

$(NAME): $(OBJS)
	$(CXX) $(CXXFLAGS) $(OBJS) -o $@

# The object directory is created inside the recipe on purpose: a directory
# used as a prerequisite changes its timestamp and causes needless relinking.
$(OBJ_DIR)/%.o: $(SRC_DIR)/%.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(CPPFLAGS) -c $< -o $@

clean:
	rm -rf $(OBJ_DIR)

fclean: clean
	rm -f $(NAME)

# Running make again (instead of "re: fclean all") keeps "make -j re" safe.
re: fclean
	$(MAKE) all

-include $(DEPS)

.PHONY: all clean fclean re
