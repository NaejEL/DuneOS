"""SPEC-release-02 criteria 1, 2, 5, 6 and 12 — the shape of release.yml and
docs.yml, read from the git index (LEG-38)."""

import subprocess
from pathlib import Path

import pytest
import yaml

REPO_ROOT = Path(__file__).resolve().parents[3]


def workflow(name):
    path = f".github/workflows/{name}"
    sha = subprocess.run(["git", "-C", str(REPO_ROOT), "ls-files", "-s", "--", path],
                         capture_output=True, check=True).stdout.decode().split()[1]
    text = subprocess.run(["git", "-C", str(REPO_ROOT), "cat-file", "blob", sha],
                          capture_output=True, check=True).stdout.decode()
    data = yaml.safe_load(text)
    if True in data:  # YAML 1.1 reads the key `on` as a boolean
        data["on"] = data.pop(True)
    return data, text


@pytest.fixture(scope="module")
def release_yml():
    return workflow("release.yml")


def run_text(job):
    return "\n".join(s.get("run", "") for s in job["steps"])


def test_the_only_trigger_is_a_v_tag_push(release_yml):
    assert release_yml[0]["on"] == {"push": {"tags": ["v*"]}}


def test_the_default_token_can_only_read_contents(release_yml):
    assert release_yml[0]["permissions"] == {"contents": "read"}


def test_only_publish_writes_contents_and_only_pages_runs_actions(release_yml):
    jobs = release_yml[0]["jobs"]
    assert {n for n, j in jobs.items() if j.get("permissions", {}).get("contents") == "write"} == {"publish"}
    assert {n for n, j in jobs.items() if "actions" in j.get("permissions", {})} == {"pages"}
    assert jobs["pages"]["permissions"]["actions"] == "write"


def test_the_four_jobs_run_in_order(release_yml):
    jobs = release_yml[0]["jobs"]
    assert list(jobs) == ["check", "build", "publish", "pages"]
    assert jobs["build"]["needs"] == "check"
    assert jobs["publish"]["needs"] == "build"
    assert jobs["pages"]["needs"] == "publish"


def test_the_build_job_runs_in_the_idf_container_over_a_derived_matrix(release_yml):
    build = release_yml[0]["jobs"]["build"]
    assert build["container"] == "espressif/idf:v6.0.1"
    checkout = next(s for s in build["steps"] if s.get("uses", "").startswith("actions/checkout"))
    assert "submodules" not in checkout.get("with", {})
    steps = build["steps"]
    fetch = steps[steps.index(checkout) + 1]["run"]
    assert "git submodule update --init --recursive --depth 1" in fetch
    assert "for i in 1 2 3" in fetch and fetch.rstrip().endswith("exit 1")
    matrix = build["strategy"]["matrix"]
    assert isinstance(matrix, str) and matrix.startswith("${{ fromJSON(")
    assert "needs.check.outputs" in matrix


def test_no_profile_or_board_name_is_written_in_the_workflow(release_yml):
    text = release_yml[1]
    for path in (REPO_ROOT / "profiles").glob("*/profile.yaml"):
        assert path.parent.name not in text, path.parent.name
    for path in (REPO_ROOT / "boards").glob("*/board.yaml"):
        assert path.parent.name not in text, path.parent.name


def test_the_build_step_passes_the_tag_to_release(release_yml):
    run = run_text(release_yml[0]["jobs"]["build"])
    assert "release --profile ${{ matrix.profile }} --tag ${{ github.ref_name }}" in run


def test_the_pages_job_asks_docs_to_run_on_main(release_yml):
    assert "gh workflow run docs.yml --ref main" in run_text(release_yml[0]["jobs"]["pages"])


def test_publish_uploads_the_names_the_naming_function_produces_and_never_deletes(release_yml):
    run = run_text(release_yml[0]["jobs"]["publish"])
    assert "dbt.release_ci stage" in run and "dist/*" in run
    assert "--clobber" in run
    assert "gh release delete" not in run


def test_publish_marks_prerelease_through_the_rule_function(release_yml):
    run = run_text(release_yml[0]["jobs"]["publish"])
    assert "dbt.release_ci prerelease" in run
    assert "$prerelease" in run
    assert "--prerelease" not in run.replace("$prerelease", "")


def test_docs_still_deploys_on_main_and_by_hand():
    data = workflow("docs.yml")[0]
    assert data["on"] == {
        "push": {"branches": ["main"],
                 "paths": ["docs/**", "mkdocs.yml", "apps/**/*.md", "apps/**/*.png",
                           "apps/**/*.jpg", "apps/**/*.gif", "apps/**/*.svg",
                           "apps/**/duneos.yaml", "sdk/**/*.md", "sdk/**/*.png",
                           "sdk/**/*.jpg", "sdk/**/*.gif", "sdk/**/*.svg", "tools/wiki/**",
                           ".github/workflows/docs.yml"]},
        "workflow_dispatch": None,
    }


def test_docs_lays_the_release_out_between_the_build_and_the_upload():
    steps = workflow("docs.yml")[0]["jobs"]["build"]["steps"]
    texts = [s.get("run", "") + s.get("uses", "") for s in steps]
    build = next(i for i, t in enumerate(texts) if "mkdocs build --strict" in t)
    upload = next(i for i, t in enumerate(texts) if "upload-pages-artifact" in t)
    layout = next(i for i, t in enumerate(texts) if "dbt.release_pages" in t)
    assert build < layout < upload
    assert steps[layout]["env"]["GH_TOKEN"] == "${{ github.token }}"
    assert "--site site" in steps[layout]["run"]


def test_the_docs_deploy_job_is_unchanged():
    deploy = workflow("docs.yml")[0]["jobs"]["deploy"]
    assert deploy["environment"]["name"] == "github-pages"
    assert [s.get("uses") for s in deploy["steps"]] == ["actions/deploy-pages@v4"]
