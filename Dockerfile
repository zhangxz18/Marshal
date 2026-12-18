FROM ubuntu:18.04

ENV DEBIAN_FRONTEND=noninteractive
WORKDIR /work

# 0) 换国内源（18.04 用正常源，不用 old-releases）
RUN sed -i 's@http://archive.ubuntu.com/ubuntu/@http://mirrors.tuna.tsinghua.edu.cn/ubuntu/@g' /etc/apt/sources.list && \
    sed -i 's@http://security.ubuntu.com/ubuntu/@http://mirrors.tuna.tsinghua.edu.cn/ubuntu/@g' /etc/apt/sources.list

# 1) 系统依赖：gcc-5/g++-5, python2/python3, 构建工具
RUN apt-get update && apt-get install -y --no-install-recommends \
    gcc-5 g++-5 \
    build-essential \
    python2.7 python2.7-dev \
    python3 python3-dev python3-pip \
    python3-setuptools python3-wheel \
    python-pip \
    git ca-certificates wget pkg-config \
 && rm -rf /var/lib/apt/lists/*

# 2) 固定默认编译器为 gcc-5 / g++-5（建议启用，避免误用更高版本）
# RUN update-alternatives --install /usr/bin/gcc gcc /usr/bin/gcc-5 50 && \
#     update-alternatives --install /usr/bin/g++ g++ /usr/bin/g++-5 50

# 先设置 pip 国内源
RUN printf "[global]\nindex-url = https://pypi.tuna.tsinghua.edu.cn/simple\ntrusted-host = pypi.tuna.tsinghua.edu.cn\n" > /etc/pip.conf


# 再升级 pip / setuptools / wheel
RUN python3 -m pip install --no-cache-dir --upgrade pip setuptools wheel

# 4) Python3 科研依赖（画图/数值）
COPY requirements_docker.txt /tmp/requirements.txt
RUN python3 -m pip install --no-cache-dir -r /tmp/requirements.txt
RUN update-alternatives --install /usr/bin/python python /usr/bin/python3 1

CMD ["/bin/bash"]
