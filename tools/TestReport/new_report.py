"""从项目 Word 模板新建测试报告，保留目录、题注、页码域和正文样式。"""
import argparse
from datetime import date
from pathlib import Path
import re
from xml.dom import minidom
from zipfile import ZipFile, ZIP_DEFLATED

TEMPLATE = Path(__file__).with_name("测试报告模板_V2.0.dotx")


def create_report(output, title, author="", version="V1.0", revision="", day=None):
    output = Path(output)
    values = {
        "【测试项目】测试报告": title.strip(),
        "【编制人】": author.strip(),
        "年/月/日": (day or date.today()).strftime("%Y/%m/%d"),
        "V1.0": version.strip(),
    }
    if output.suffix.lower() != ".docx" or not title.strip() or not version.strip():
        raise ValueError("请填写标题、版本并指定 .docx 文件")
    if any(re.search(r"[\x00-\x1f]", value) for value in (*values.values(), revision)):
        raise ValueError("封面字段请使用单行文字")
    fields = re.compile("|".join(map(re.escape, values)))
    output.parent.mkdir(parents=True, exist_ok=True)
    with ZipFile(TEMPLATE) as source, ZipFile(output, "x", ZIP_DEFLATED) as target:
        for name in source.namelist():
            data = source.read(name)
            if name == "[Content_Types].xml":
                data = data.replace(b".template.main+xml", b".document.main+xml")
            elif name in ("word/document.xml", "word/header1.xml"):
                with minidom.parseString(data) as doc:
                    for node in doc.getElementsByTagName("w:t"):
                        if node.firstChild:
                            node.firstChild.data = fields.sub(
                                lambda match: values[match[0]], node.firstChild.data
                            )
                    if name == "word/document.xml" and revision.strip():
                        # 封面第五行在版本号和修订说明之间保留制表位。
                        cover = doc.getElementsByTagName("w:tbl")[0]
                        cell = cover.getElementsByTagName("w:tc")[-1]
                        cell.getElementsByTagName("w:t")[-1].appendChild(
                            doc.createTextNode(revision.strip())
                        )
                    data = doc.toxml(encoding="utf-8")
            target.writestr(name, data)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("title", help="报告完整标题，建议不超过一行")
    parser.add_argument("-o", "--output", type=Path, required=True)
    parser.add_argument("--author", default="")
    parser.add_argument("--version", default="V1.0")
    parser.add_argument("--revision", default="", help="当前版本的修订内容，默认留空")
    parser.add_argument("--date", type=date.fromisoformat, default=date.today(), help="YYYY-MM-DD")
    args = parser.parse_args()
    create_report(args.output, args.title, args.author, args.version, args.revision, args.date)
    print(args.output)
