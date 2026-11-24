-- 聊天室业务表
USE `Learning_Schema`;

CREATE TABLE IF NOT EXISTS users (
    id            BIGINT UNSIGNED NOT NULL AUTO_INCREMENT,
    username      VARCHAR(32)  NOT NULL                COMMENT '登录名，唯一，大小写不敏感',
    password_hash CHAR(60) CHARACTER SET ascii COLLATE ascii_bin NOT NULL COMMENT 'bcrypt 哈希，禁止明文',
    nickname      VARCHAR(32)  NOT NULL                COMMENT '显示昵称，可重复可修改',
    avatar_url    VARCHAR(255) DEFAULT NULL            COMMENT '头像地址',
    signature     VARCHAR(128) DEFAULT NULL            COMMENT '个性签名',
    status        TINYINT      NOT NULL DEFAULT 0      COMMENT '0 正常 / 1 禁用',
    last_login_at DATETIME     DEFAULT NULL,
    last_login_ip VARCHAR(45)  DEFAULT NULL            COMMENT '留 45 位兼容 IPv6',
    created_at    DATETIME     NOT NULL DEFAULT CURRENT_TIMESTAMP,
    updated_at    DATETIME     NOT NULL DEFAULT CURRENT_TIMESTAMP ON UPDATE CURRENT_TIMESTAMP,
    PRIMARY KEY (id),
    UNIQUE KEY uk_username (username),
    KEY idx_nickname (nickname)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_0900_ai_ci COMMENT='用户账号';

CREATE TABLE IF NOT EXISTS rooms (
    id          BIGINT UNSIGNED NOT NULL AUTO_INCREMENT,
    name        VARCHAR(64)  NOT NULL,
    description VARCHAR(255) DEFAULT NULL,
    owner_id    BIGINT UNSIGNED NOT NULL COMMENT '创建者',
    is_public   TINYINT NOT NULL DEFAULT 1 COMMENT '1 公开 / 0 私有',
    created_at  DATETIME NOT NULL DEFAULT CURRENT_TIMESTAMP,
    PRIMARY KEY (id),
    UNIQUE KEY uk_name (name),
    KEY idx_owner (owner_id),
    CONSTRAINT fk_rooms_owner FOREIGN KEY (owner_id) REFERENCES users (id) ON DELETE RESTRICT
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_0900_ai_ci COMMENT='聊天室/群组';

CREATE TABLE IF NOT EXISTS room_members (
    room_id   BIGINT UNSIGNED NOT NULL,
    user_id   BIGINT UNSIGNED NOT NULL,
    role      TINYINT NOT NULL DEFAULT 0 COMMENT '0 成员 / 1 管理员 / 2 群主',
    joined_at DATETIME NOT NULL DEFAULT CURRENT_TIMESTAMP,
    PRIMARY KEY (room_id, user_id),
    KEY idx_user (user_id),
    CONSTRAINT fk_rm_room FOREIGN KEY (room_id) REFERENCES rooms (id) ON DELETE CASCADE,
    CONSTRAINT fk_rm_user FOREIGN KEY (user_id) REFERENCES users (id) ON DELETE CASCADE
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_0900_ai_ci COMMENT='聊天室成员';

CREATE TABLE IF NOT EXISTS messages (
    id          BIGINT UNSIGNED NOT NULL AUTO_INCREMENT,
    room_id     BIGINT UNSIGNED NOT NULL DEFAULT 0 COMMENT '0 表示私聊',
    sender_id   BIGINT UNSIGNED NOT NULL,
    receiver_id BIGINT UNSIGNED DEFAULT NULL COMMENT '私聊对象；群聊为 NULL',
    msg_type    TINYINT  NOT NULL DEFAULT 0 COMMENT '0 文本 / 1 图片 / 2 文件 / 3 系统消息',
    content     TEXT     NOT NULL,
    is_deleted  TINYINT  NOT NULL DEFAULT 0 COMMENT '1 已撤回/软删除',
    created_at  DATETIME(3) NOT NULL DEFAULT CURRENT_TIMESTAMP(3),
    PRIMARY KEY (id),
    KEY idx_room (room_id, id),
    KEY idx_private (receiver_id, sender_id, id),
    KEY idx_sender (sender_id, created_at),
    CONSTRAINT fk_msg_sender FOREIGN KEY (sender_id) REFERENCES users (id) ON DELETE RESTRICT
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_0900_ai_ci COMMENT='聊天消息';
